/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/network.h>
#include <watch/bond_store.h>

#include <errno.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/classic/classic.h>
#include <zephyr/bluetooth/classic/hfp_hf.h>
#include <zephyr/bluetooth/classic/l2cap_br.h>
#include <zephyr/bluetooth/classic/sdp.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/l2cap.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/sntp.h>
#include <zephyr/net_buf.h>
#if defined(CONFIG_BT_SETTINGS)
#include <zephyr/settings/settings.h>
#endif
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/clock.h>

LOG_MODULE_REGISTER(watch_network, LOG_LEVEL_INF);

K_MUTEX_DEFINE(network_lock);
static struct watch_network_status network_status;

#define BNEP_MTU 1691
#define BNEP_PACKET_CONTROL 0x01
#define BNEP_PACKET_GENERAL_ETHERNET 0x00
#define BNEP_PACKET_COMPRESSED_ETHERNET 0x02
#define BNEP_PACKET_COMPRESSED_ETHERNET_SOURCE_ONLY 0x03
#define BNEP_PACKET_COMPRESSED_ETHERNET_DEST_ONLY 0x04
#define BNEP_PACKET_TYPE_MASK 0x7f
#define BNEP_PACKET_EXTENSION 0x80
#define BNEP_CONTROL_SETUP_CONNECTION_REQUEST 0x01
#define BNEP_CONTROL_SETUP_CONNECTION_RESPONSE 0x02
#define BNEP_SETUP_SUCCESS 0x0000
#define WATCH_COD_WRISTWATCH 0x000704
#define WATCH_COD_WRISTWATCH_NETWORKING 0x020704
#define WATCH_COD_WRISTWATCH_AUDIO_NETWORKING 0x220704
#define PAN_PROFILE_VERSION 0x0100

static struct bt_sdp_attribute panu_sdp_attrs[] = {
	BT_SDP_NEW_SERVICE,
	BT_SDP_LIST(
		BT_SDP_ATTR_SVCLASS_ID_LIST,
		BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 3),
		BT_SDP_DATA_ELEM_LIST(
		{
			BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
			BT_SDP_ARRAY_16(BT_SDP_PANU_SVCLASS)
		},
		)
	),
	BT_SDP_LIST(
		BT_SDP_ATTR_PROTO_DESC_LIST,
		BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 27),
		BT_SDP_DATA_ELEM_LIST(
		{
			BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 6),
			BT_SDP_DATA_ELEM_LIST(
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
				BT_SDP_ARRAY_16(BT_SDP_PROTO_L2CAP)
			},
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
				BT_SDP_ARRAY_16(BT_SDP_PROTO_BNEP)
			},
			)
		},
		{
			BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 17),
			BT_SDP_DATA_ELEM_LIST(
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
				BT_SDP_ARRAY_16(BT_SDP_PROTO_BNEP)
			},
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
				BT_SDP_ARRAY_16(PAN_PROFILE_VERSION)
			},
			{
				BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 9),
				BT_SDP_DATA_ELEM_LIST(
				{
					BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
					BT_SDP_ARRAY_16(NET_ETH_PTYPE_IP)
				},
				{
					BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
					BT_SDP_ARRAY_16(NET_ETH_PTYPE_ARP)
				},
				{
					BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
					BT_SDP_ARRAY_16(NET_ETH_PTYPE_IPV6)
				},
				)
			},
			)
		},
		)
	),
	BT_SDP_LIST(
		BT_SDP_ATTR_PROFILE_DESC_LIST,
		BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 8),
		BT_SDP_DATA_ELEM_LIST(
		{
			BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 6),
			BT_SDP_DATA_ELEM_LIST(
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
				BT_SDP_ARRAY_16(BT_SDP_PANU_SVCLASS)
			},
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
				BT_SDP_ARRAY_16(PAN_PROFILE_VERSION)
			},
			)
		},
		)
	),
	BT_SDP_SERVICE_NAME("Personal Ad-hoc User Service"),
	{
		BT_SDP_ATTR_SECURITY_DESC,
		{ BT_SDP_TYPE_SIZE(BT_SDP_UINT16), BT_SDP_ARRAY_16(0x0001) }
	},
};

static struct bt_sdp_record panu_sdp_record = BT_SDP_RECORD(panu_sdp_attrs);

NET_BUF_POOL_DEFINE(nap_sdp_pool, 4, BT_L2CAP_BUF_SIZE(CONFIG_BT_L2CAP_TX_MTU),
		    CONFIG_BT_CONN_TX_USER_DATA_SIZE, NULL);
NET_BUF_POOL_DEFINE(bnep_rx_pool, 4, BT_L2CAP_BUF_SIZE(BNEP_MTU),
		    CONFIG_BT_CONN_TX_USER_DATA_SIZE, NULL);
NET_BUF_POOL_DEFINE(bnep_tx_pool, 4, BT_L2CAP_BUF_SIZE(BNEP_MTU),
		    CONFIG_BT_CONN_TX_USER_DATA_SIZE, NULL);

static struct bt_l2cap_br_chan bnep_chan;
static struct bt_conn *pending_bnep_conn;
static uint16_t pending_bnep_psm;
static bool br_connected;
static bt_addr_t last_peer;
static bool last_peer_valid;
static bool reconnect_suppressed;
static struct bt_hfp_hf *active_hfp;

static void hfp_connected(struct bt_conn *conn, struct bt_hfp_hf *hf)
{
	const bt_addr_t *peer = bt_conn_get_dst_br(conn);
	char addr[BT_ADDR_STR_LEN];

	bt_addr_to_str(peer, addr, sizeof(addr));
	active_hfp = hf;
	LOG_INF("Bluetooth HFP: service-level connection established: peer=%s", addr);
}

static void hfp_disconnected(struct bt_hfp_hf *hf)
{
	if (active_hfp == hf) {
		active_hfp = NULL;
	}
	LOG_INF("Bluetooth HFP: service-level connection disconnected");
}

static void hfp_sco_connected(struct bt_hfp_hf *hf, struct bt_conn *sco_conn)
{
	ARG_UNUSED(hf);
	ARG_UNUSED(sco_conn);
	LOG_WRN("Bluetooth HFP: SCO audio requested, but watch audio routing is not ready");
}

static void hfp_sco_disconnected(struct bt_conn *sco_conn, uint8_t reason)
{
	ARG_UNUSED(sco_conn);
	LOG_INF("Bluetooth HFP: SCO audio disconnected: reason=0x%02x", reason);
}

static struct bt_hfp_hf_cb hfp_callbacks = {
	.connected = hfp_connected,
	.disconnected = hfp_disconnected,
	.sco_connected = hfp_sco_connected,
	.sco_disconnected = hfp_sco_disconnected,
};

static void log_br_bond(const struct bt_br_bond_info *info, void *user_data)
{
	char peer[BT_ADDR_STR_LEN];
	unsigned int *count = user_data;

	bt_addr_to_str(&info->addr, peer, sizeof(peer));
	(*count)++;
	LOG_INF("Bluetooth Classic bond[%u]: peer=%s", *count, peer);
}

static void log_br_bond_state(const char *event, const bt_addr_t *peer)
{
	char addr[BT_ADDR_STR_LEN] = "none";
	unsigned int count = 0U;
	bool peer_bonded = false;

	if (peer != NULL) {
		bt_addr_to_str(peer, addr, sizeof(addr));
		peer_bonded = bt_br_bond_exists(peer);
	}
	bt_br_foreach_bond(log_br_bond, &count);
	LOG_INF("Bluetooth Classic bond state (%s): count=%u peer=%s bonded=%u "
		"settings=%u bond_flash=1", event, count, addr, peer_bonded,
		IS_ENABLED(CONFIG_BT_SETTINGS));
}

struct bnep_net_context {
	struct net_if *iface;
	uint8_t local_addr[6];
	uint8_t remote_addr[6];
	bool session_up;
};

static struct bnep_net_context bnep_net = {
	/* Replaced with the controller identity after Bluetooth starts. */
	.local_addr = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 },
};
static struct net_mgmt_event_callback ipv4_mgmt_cb;
K_SEM_DEFINE(network_online_sem, 0, 1);
#define NETWORK_SERVICE_STACK_SIZE 3072
K_THREAD_STACK_DEFINE(network_service_stack, NETWORK_SERVICE_STACK_SIZE);
static struct k_thread network_service_thread;

static int configure_br_scan(bool force_reset)
{
	int err;

	if (force_reset) {
		err = bt_br_set_discoverable(false, false);
		if (err != 0 && err != -EALREADY) {
			return err;
		}
		err = bt_br_set_connectable(false, NULL);
		if (err != 0 && err != -EALREADY) {
			return err;
		}
	}

	err = bt_br_page_scan_update_param(BT_BR_PAGE_SCAN_PARAM_FAST_R1);
	if (err != 0) {
		return err;
	}
	err = bt_br_inquiry_scan_update_param(
		BT_BR_INQUIRY_SCAN_PARAM(0x00a0, 0x0012, BT_BR_SCAN_TYPE_INTERLACED));
	if (err != 0) {
		return err;
	}

	err = bt_br_set_connectable(true, NULL);
	if (err != 0 && err != -EALREADY) {
		return err;
	}
	err = bt_br_set_discoverable(true, false);
	if (err != 0 && err != -EALREADY) {
		return err;
	}

	return 0;
}

static void restore_br_scan_work_handler(struct k_work *work)
{
	int err;

	ARG_UNUSED(work);
	if (br_connected) {
		return;
	}

	err = configure_br_scan(true);
	if (err != 0) {
		LOG_ERR("Bluetooth Classic scan restore failed: %d", err);
		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.last_error = err;
		k_mutex_unlock(&network_lock);
		return;
	}

	(void)bt_br_set_class_of_device(WATCH_COD_WRISTWATCH_AUDIO_NETWORKING);
	LOG_INF("Bluetooth Classic fast connectable/discoverable scan restored");
	log_br_bond_state("scan-restored", last_peer_valid ? &last_peer : NULL);
}

static K_WORK_DELAYABLE_DEFINE(restore_br_scan_work, restore_br_scan_work_handler);

static void reconnect_br_work_handler(struct k_work *work)
{
	struct bt_conn *conn;
	char peer[BT_ADDR_STR_LEN];

	ARG_UNUSED(work);
	if (br_connected || reconnect_suppressed || !last_peer_valid ||
	    !bt_br_bond_exists(&last_peer)) {
		return;
	}

	bt_addr_to_str(&last_peer, peer, sizeof(peer));
	conn = bt_conn_create_br(&last_peer, BT_BR_CONN_PARAM_DEFAULT);
	if (conn == NULL) {
		LOG_WRN("Bluetooth Classic reconnect to %s could not start", peer);
		return;
	}

	LOG_INF("Bluetooth Classic reconnecting to bonded phone %s", peer);
	bt_conn_unref(conn);
}

static K_WORK_DELAYABLE_DEFINE(reconnect_br_work, reconnect_br_work_handler);

static void remember_br_bond(const struct bt_br_bond_info *info, void *user_data)
{
	ARG_UNUSED(user_data);
	if (!last_peer_valid) {
		bt_addr_copy(&last_peer, &info->addr);
		last_peer_valid = true;
	}
}

static void bt_addr_to_ethernet(const bt_addr_t *bt_addr, uint8_t ethernet_addr[6])
{
	for (size_t i = 0; i < 6U; i++) {
		ethernet_addr[i] = bt_addr->val[5U - i];
	}
}

static int bnep_eth_send(const struct device *dev, struct net_pkt *pkt)
{
	struct net_buf *buf;
	size_t frame_len = net_pkt_get_len(pkt);
	uint8_t *frame;
	int err;

	ARG_UNUSED(dev);

	if (!bnep_net.session_up || bnep_chan.chan.conn == NULL) {
		return -ENETDOWN;
	}
	if (frame_len > (BNEP_MTU - 1U)) {
		return -EMSGSIZE;
	}

	buf = net_buf_alloc(&bnep_tx_pool, K_NO_WAIT);
	if (buf == NULL) {
		return -ENOMEM;
	}
	net_buf_reserve(buf, BT_L2CAP_CHAN_SEND_RESERVE);
	net_buf_add_u8(buf, BNEP_PACKET_GENERAL_ETHERNET);
	frame = net_buf_add(buf, frame_len);
	err = net_pkt_read(pkt, frame, frame_len);
	if (err != 0) {
		net_buf_unref(buf);
		return err;
	}

	err = bt_l2cap_chan_send(&bnep_chan.chan, buf);
	if (err < 0) {
		net_buf_unref(buf);
		return err;
	}

	return 0;
}

static void bnep_eth_iface_init(struct net_if *iface)
{
	bnep_net.iface = iface;
	ethernet_init(iface);
	net_if_set_link_addr(iface, bnep_net.local_addr,
			     sizeof(bnep_net.local_addr), NET_LINK_ETHERNET);
	net_if_carrier_off(iface);
}

static int bnep_eth_dev_init(const struct device *dev)
{
	ARG_UNUSED(dev);
	return 0;
}

static const struct ethernet_api bnep_eth_api = {
	.iface_api.init = bnep_eth_iface_init,
	.send = bnep_eth_send,
};

ETH_NET_DEVICE_INIT(bnep_eth, "bnep0", bnep_eth_dev_init, NULL,
		    &bnep_net, NULL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
		    &bnep_eth_api, NET_ETH_MTU);

static void ipv4_event_handler(struct net_mgmt_event_callback *cb,
			       uint64_t event, struct net_if *iface)
{
	struct net_in_addr *address;
	char text[NET_IPV4_ADDR_LEN];

	ARG_UNUSED(cb);

	if (event != NET_EVENT_IPV4_DHCP_BOUND || iface != bnep_net.iface) {
		return;
	}

	address = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
	if (address == NULL || net_addr_ntop(NET_AF_INET, address, text, sizeof(text)) == NULL) {
		LOG_WRN("Bluetooth PAN: DHCP bound without a readable IPv4 address");
		return;
	}

	k_mutex_lock(&network_lock, K_FOREVER);
	network_status.state = WATCH_NETWORK_ONLINE;
	network_status.last_error = 0;
	k_mutex_unlock(&network_lock);
	LOG_INF("Bluetooth PAN: IPv4 online via phone: %s", text);
	k_sem_give(&network_online_sem);
}

static void network_service_entry(void *arg1, void *arg2, void *arg3)
{
	static const char *const time_servers[] = {
		"ntp.ntsc.ac.cn",
		"ntp1.aliyun.com",
		"ntp1.tencent.com",
		"time.cloudflare.com",
		"time.google.com",
	};

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	for (;;) {
		struct sntp_time sntp_time;
		struct timespec realtime;
		int err = -ENETDOWN;

		k_sem_take(&network_online_sem, K_FOREVER);
		if (!bnep_net.session_up) {
			continue;
		}

		for (size_t i = 0; i < ARRAY_SIZE(time_servers); i++) {
			err = sntp_simple(time_servers[i], 5000U, &sntp_time);
			if (err == 0) {
				LOG_INF("Bluetooth PAN: DNS and SNTP succeeded via %s",
					time_servers[i]);
				break;
			}
			LOG_WRN("Bluetooth PAN: SNTP server %s failed: %d",
				time_servers[i], err);
		}
		if (err != 0) {
			k_mutex_lock(&network_lock, K_FOREVER);
			network_status.last_error = err;
			k_mutex_unlock(&network_lock);
			continue;
		}

		realtime.tv_sec = (time_t)sntp_time.seconds;
		realtime.tv_nsec = (long)(((uint64_t)sntp_time.fraction * NSEC_PER_SEC) >> 32);
		err = sys_clock_settime(SYS_CLOCK_REALTIME, &realtime);
		if (err != 0) {
			LOG_ERR("Bluetooth PAN: could not set realtime clock: %d", err);
			k_mutex_lock(&network_lock, K_FOREVER);
			network_status.last_error = err;
			k_mutex_unlock(&network_lock);
			continue;
		}

		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.time_synced = true;
		network_status.unix_time = (int64_t)sntp_time.seconds;
		network_status.last_error = 0;
		k_mutex_unlock(&network_lock);
		LOG_INF("Bluetooth PAN: realtime clock synchronized: unix=%llu",
			sntp_time.seconds);
	}
}

static void bnep_net_session_start(void)
{
	if (bnep_net.iface == NULL) {
		LOG_ERR("Bluetooth PAN: Ethernet interface is unavailable");
		return;
	}

	bnep_net.session_up = true;
	net_if_carrier_on(bnep_net.iface);
	(void)net_if_up(bnep_net.iface);
	net_dhcpv4_start(bnep_net.iface);
	LOG_INF("Bluetooth PAN: Ethernet carrier up; DHCPv4 started");
}

static void bnep_net_session_stop(void)
{
	if (!bnep_net.session_up) {
		return;
	}

	bnep_net.session_up = false;
	if (bnep_net.iface != NULL) {
		net_dhcpv4_stop(bnep_net.iface);
		net_if_carrier_off(bnep_net.iface);
	}
}

static void clear_pending_bnep(void)
{
	if (pending_bnep_conn != NULL) {
		bt_conn_unref(pending_bnep_conn);
		pending_bnep_conn = NULL;
	}
	pending_bnep_psm = 0U;
}

static struct net_buf *bnep_alloc_buf(struct bt_l2cap_chan *chan)
{
	ARG_UNUSED(chan);
	return net_buf_alloc(&bnep_rx_pool, K_NO_WAIT);
}

static int bnep_send_setup_request(struct bt_l2cap_chan *chan)
{
	struct net_buf *buf;
	int err;

	buf = net_buf_alloc(&bnep_tx_pool, K_NO_WAIT);
	if (buf == NULL) {
		return -ENOMEM;
	}
	net_buf_reserve(buf, BT_L2CAP_CHAN_SEND_RESERVE);
	net_buf_add_u8(buf, BNEP_PACKET_CONTROL);
	net_buf_add_u8(buf, BNEP_CONTROL_SETUP_CONNECTION_REQUEST);
	net_buf_add_u8(buf, sizeof(uint16_t));
	net_buf_add_be16(buf, BT_SDP_NAP_SVCLASS);
	net_buf_add_be16(buf, BT_SDP_PANU_SVCLASS);

	err = bt_l2cap_chan_send(chan, buf);
	if (err < 0) {
		net_buf_unref(buf);
	}
	return err;
}

static void bnep_l2cap_connected(struct bt_l2cap_chan *chan)
{
	int err;

	LOG_INF("Bluetooth PAN: BNEP L2CAP connected; sending PANU->NAP setup");
	err = bnep_send_setup_request(chan);
	if (err < 0) {
		LOG_ERR("Bluetooth PAN: BNEP setup request send failed: %d", err);
		(void)bt_l2cap_chan_disconnect(chan);
	}
}

static void bnep_l2cap_disconnected(struct bt_l2cap_chan *chan)
{
	ARG_UNUSED(chan);
	bnep_net_session_stop();
	k_mutex_lock(&network_lock, K_FOREVER);
	network_status.pan_available = false;
	k_mutex_unlock(&network_lock);
	LOG_INF("Bluetooth PAN: BNEP channel disconnected");
}

static int bnep_skip_extensions(struct net_buf *buf)
{
	bool more;

	do {
		uint8_t type;
		uint8_t length;

		if (buf->len < 2U) {
			return -EMSGSIZE;
		}
		type = net_buf_pull_u8(buf);
		length = net_buf_pull_u8(buf);
		more = (type & BNEP_PACKET_EXTENSION) != 0U;
		if (buf->len < length) {
			return -EMSGSIZE;
		}
		(void)net_buf_pull_mem(buf, length);
	} while (more);

	return 0;
}

static int bnep_deliver_ethernet(uint8_t header, struct net_buf *buf)
{
	uint8_t destination[6];
	uint8_t source[6];
	uint8_t protocol[2];
	uint8_t type = header & BNEP_PACKET_TYPE_MASK;
	struct net_pkt *pkt;
	size_t frame_len;
	int err;

	switch (type) {
	case BNEP_PACKET_GENERAL_ETHERNET:
		if (buf->len < 14U) {
			return -EMSGSIZE;
		}
		memcpy(destination, net_buf_pull_mem(buf, sizeof(destination)),
		       sizeof(destination));
		memcpy(source, net_buf_pull_mem(buf, sizeof(source)), sizeof(source));
		memcpy(protocol, net_buf_pull_mem(buf, sizeof(protocol)), sizeof(protocol));
		break;
	case BNEP_PACKET_COMPRESSED_ETHERNET:
		if (buf->len < sizeof(protocol)) {
			return -EMSGSIZE;
		}
		memcpy(destination, bnep_net.local_addr, sizeof(destination));
		memcpy(source, bnep_net.remote_addr, sizeof(source));
		memcpy(protocol, net_buf_pull_mem(buf, sizeof(protocol)), sizeof(protocol));
		break;
	case BNEP_PACKET_COMPRESSED_ETHERNET_SOURCE_ONLY:
		if (buf->len < (sizeof(source) + sizeof(protocol))) {
			return -EMSGSIZE;
		}
		memcpy(destination, bnep_net.local_addr, sizeof(destination));
		memcpy(source, net_buf_pull_mem(buf, sizeof(source)), sizeof(source));
		memcpy(protocol, net_buf_pull_mem(buf, sizeof(protocol)), sizeof(protocol));
		break;
	case BNEP_PACKET_COMPRESSED_ETHERNET_DEST_ONLY:
		if (buf->len < (sizeof(destination) + sizeof(protocol))) {
			return -EMSGSIZE;
		}
		memcpy(destination, net_buf_pull_mem(buf, sizeof(destination)),
		       sizeof(destination));
		memcpy(source, bnep_net.remote_addr, sizeof(source));
		memcpy(protocol, net_buf_pull_mem(buf, sizeof(protocol)), sizeof(protocol));
		break;
	default:
		return -ENOTSUP;
	}

	if ((header & BNEP_PACKET_EXTENSION) != 0U) {
		err = bnep_skip_extensions(buf);
		if (err != 0) {
			return err;
		}
	}

	if (bnep_net.iface == NULL) {
		return -ENODEV;
	}
	frame_len = 14U + net_buf_frags_len(buf);
	pkt = net_pkt_rx_alloc_with_buffer(bnep_net.iface, frame_len,
					   NET_AF_UNSPEC, 0, K_NO_WAIT);
	if (pkt == NULL) {
		return -ENOMEM;
	}

	err = net_pkt_write(pkt, destination, sizeof(destination));
	if (err == 0) {
		err = net_pkt_write(pkt, source, sizeof(source));
	}
	if (err == 0) {
		err = net_pkt_write(pkt, protocol, sizeof(protocol));
	}
	for (struct net_buf *fragment = buf; err == 0 && fragment != NULL;
	     fragment = fragment->frags) {
		err = net_pkt_write(pkt, fragment->data, fragment->len);
	}
	if (err != 0) {
		net_pkt_unref(pkt);
		return err;
	}

	err = net_recv_data(bnep_net.iface, pkt);
	if (err != 0) {
		net_pkt_unref(pkt);
	}
	return err;
}

static int bnep_l2cap_recv(struct bt_l2cap_chan *chan, struct net_buf *buf)
{
	uint8_t header;
	uint16_t response;
	int err;

	ARG_UNUSED(chan);

	if (buf->len == 0U) {
		LOG_DBG("Bluetooth PAN: empty BNEP packet");
		return 0;
	}

	header = buf->data[0];
	if (buf->len >= 4U && (header & BNEP_PACKET_TYPE_MASK) == BNEP_PACKET_CONTROL &&
	    buf->data[1] == BNEP_CONTROL_SETUP_CONNECTION_RESPONSE) {
		response = sys_get_be16(&buf->data[2]);
		if (response != BNEP_SETUP_SUCCESS) {
			LOG_ERR("Bluetooth PAN: PANU setup rejected: 0x%04x", response);
			return 0;
		}

		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.pan_available = true;
		network_status.last_error = 0;
		k_mutex_unlock(&network_lock);
		(void)bt_br_set_class_of_device(WATCH_COD_WRISTWATCH_NETWORKING);
		LOG_INF("Bluetooth PAN: PANU session established; Ethernet adapter is next");
		bnep_net_session_start();
		return 0;
	}

	if ((header & BNEP_PACKET_TYPE_MASK) == BNEP_PACKET_CONTROL) {
		LOG_DBG("Bluetooth PAN: unhandled BNEP control packet len=%u", buf->len);
		return 0;
	}

	(void)net_buf_pull_u8(buf);
	err = bnep_deliver_ethernet(header, buf);
	if (err != 0) {
		LOG_WRN("Bluetooth PAN: BNEP Ethernet receive failed: %d", err);
	}
	return 0;
}

static const struct bt_l2cap_chan_ops bnep_l2cap_ops = {
	.alloc_buf = bnep_alloc_buf,
	.recv = bnep_l2cap_recv,
	.connected = bnep_l2cap_connected,
	.disconnected = bnep_l2cap_disconnected,
};

static int bnep_connect(struct bt_conn *conn, uint16_t psm)
{
	bnep_chan = (struct bt_l2cap_br_chan) {
		.chan.ops = &bnep_l2cap_ops,
		.rx.mtu = BNEP_MTU,
		.required_sec_level = BT_SECURITY_L2,
	};

	return bt_l2cap_chan_connect(conn, &bnep_chan.chan, psm);
}

static int bnep_connect_when_secure(struct bt_conn *conn, uint16_t psm)
{
	bt_security_t level = bt_conn_get_security(conn);
	int err;

	clear_pending_bnep();
	pending_bnep_conn = bt_conn_ref(conn);
	pending_bnep_psm = psm;

	if (level >= BT_SECURITY_L2) {
		LOG_INF("Bluetooth PAN: BR/EDR security ready: level=%u", level);
		err = bnep_connect(conn, psm);
		clear_pending_bnep();
		return err;
	}

	LOG_INF("Bluetooth PAN: waiting for BR/EDR pairing/encryption: level=%u", level);
	err = bt_conn_set_security(conn, BT_SECURITY_L2);
	if (err != 0 && err != -EBUSY && err != -EALREADY) {
		LOG_ERR("Bluetooth PAN: could not request BR/EDR security: %d", err);
		clear_pending_bnep();
		return err;
	}

	return 0;
}

static int get_bnep_version(const struct net_buf *record, uint16_t *version)
{
	struct bt_sdp_attribute protocols;
	struct bt_sdp_attr_value value;
	int err;

	err = bt_sdp_get_attr(record, BT_SDP_ATTR_PROTO_DESC_LIST, &protocols);
	if (err != 0) {
		return err;
	}
	err = bt_sdp_attr_read(&protocols, BT_UUID_DECLARE_16(BT_SDP_PROTO_BNEP), &value);
	if (err != 0) {
		return err;
	}
	if (value.type != BT_SDP_ATTR_VALUE_TYPE_UINT || value.uint.size != sizeof(uint16_t)) {
		return -EINVAL;
	}

	*version = value.uint.u16;
	return 0;
}

static uint8_t nap_sdp_discover_cb(struct bt_conn *conn,
				   struct bt_sdp_client_result *result,
				   const struct bt_sdp_discover_params *params)
{
	uint16_t psm = 0;
	uint16_t bnep_version = 0;
	int psm_err;
	int version_err;
	int connect_err;

	ARG_UNUSED(conn);
	ARG_UNUSED(params);

	if (result == NULL || result->resp_buf == NULL) {
		LOG_WRN("Bluetooth PAN unavailable: enable Bluetooth tethering/Internet "
			"sharing on the phone, then reconnect PAN (NAP UUID 0x1116 missing)");
		return BT_SDP_DISCOVER_UUID_STOP;
	}

	psm_err = bt_sdp_get_proto_param(result->resp_buf, BT_SDP_PROTO_L2CAP, &psm);
	version_err = get_bnep_version(result->resp_buf, &bnep_version);
	if (psm_err != 0 || version_err != 0) {
		LOG_ERR("Bluetooth PAN: invalid NAP protocol descriptors: L2CAP=%d BNEP=%d",
			psm_err, version_err);
		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.last_error = psm_err != 0 ? psm_err : version_err;
		k_mutex_unlock(&network_lock);
		return BT_SDP_DISCOVER_UUID_STOP;
	}

	k_mutex_lock(&network_lock, K_FOREVER);
	network_status.pan_available = false;
	network_status.bnep_psm = psm;
	network_status.bnep_version = bnep_version;
	network_status.last_error = 0;
	k_mutex_unlock(&network_lock);

	LOG_INF("Bluetooth PAN: phone NAP found: L2CAP PSM=0x%04x BNEP version=0x%04x",
		psm, bnep_version);
	if (psm != BT_SDP_PROTO_BNEP) {
		LOG_WRN("Bluetooth PAN: unexpected BNEP PSM 0x%04x (expected 0x%04x)",
			psm, BT_SDP_PROTO_BNEP);
	}

	connect_err = bnep_connect_when_secure(conn, psm);
	if (connect_err != 0) {
		LOG_ERR("Bluetooth PAN: BNEP L2CAP connect failed: %d", connect_err);
		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.last_error = connect_err;
		k_mutex_unlock(&network_lock);
	}

	return BT_SDP_DISCOVER_UUID_STOP;
}

static struct bt_sdp_discover_params nap_sdp_discover = {
	.type = BT_SDP_DISCOVER_SERVICE_SEARCH_ATTR,
	.func = nap_sdp_discover_cb,
	.pool = &nap_sdp_pool,
	.uuid = BT_UUID_DECLARE_16(BT_SDP_NAP_SVCLASS),
};

static void set_status(enum watch_network_state state, int error)
{
	k_mutex_lock(&network_lock, K_FOREVER);
	network_status.state = state;
	network_status.last_error = error;
	k_mutex_unlock(&network_lock);
}

static void connected(struct bt_conn *conn, uint8_t err)
{
	struct bt_conn_info info;
	char peer[BT_ADDR_STR_LEN] = {0};
	int sdp_err;

	if (err != 0U) {
		LOG_ERR("Bluetooth connection failed: HCI status 0x%02x", err);
		set_status(WATCH_NETWORK_BT_DISCOVERABLE, err);
		br_connected = false;
		(void)k_work_reschedule(&restore_br_scan_work, K_MSEC(250));
		if (!reconnect_suppressed && last_peer_valid && bt_br_bond_exists(&last_peer)) {
			(void)k_work_reschedule(&reconnect_br_work, K_SECONDS(8));
		}
		return;
	}
	if (bt_conn_get_info(conn, &info) != 0 || info.type != BT_CONN_TYPE_BR) {
		return;
	}
	br_connected = true;
	reconnect_suppressed = false;
	(void)k_work_cancel_delayable(&restore_br_scan_work);
	(void)k_work_cancel_delayable(&reconnect_br_work);
	bt_addr_copy(&last_peer, info.br.dst);
	last_peer_valid = true;
	bt_addr_to_str(info.br.dst, peer, sizeof(peer));
	bt_addr_to_ethernet(info.br.dst, bnep_net.remote_addr);
	k_mutex_lock(&network_lock, K_FOREVER);
	network_status.state = WATCH_NETWORK_BT_CONNECTED;
	network_status.last_error = 0;
	network_status.pan_available = false;
	network_status.bnep_psm = 0;
	network_status.bnep_version = 0;
	strncpy(network_status.peer, peer, sizeof(network_status.peer) - 1U);
	k_mutex_unlock(&network_lock);
	LOG_INF("Bluetooth Classic connected: peer=%s role=%s id=%u security=%u "
		"key_size=%u bonded=%u; discovering phone NAP service", peer,
		info.role == BT_CONN_ROLE_CENTRAL ? "initiator" : "acceptor", info.id,
		info.security.level, info.security.enc_key_size,
		bt_br_bond_exists(info.br.dst));

	sdp_err = bt_sdp_discover(conn, &nap_sdp_discover);
	if (sdp_err != 0) {
		LOG_ERR("Bluetooth PAN: NAP SDP discovery could not start: %d", sdp_err);
		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.last_error = sdp_err;
		k_mutex_unlock(&network_lock);
	}
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	struct bt_conn_info info;
	char peer[BT_ADDR_STR_LEN];

	if (bt_conn_get_info(conn, &info) != 0 || info.type != BT_CONN_TYPE_BR) {
		return;
	}
	bt_addr_to_str(info.br.dst, peer, sizeof(peer));
	br_connected = false;
	reconnect_suppressed = (reason == BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	(void)k_work_cancel_delayable(&reconnect_br_work);
	if (pending_bnep_conn == conn) {
		clear_pending_bnep();
	}
	k_mutex_lock(&network_lock, K_FOREVER);
	network_status.state = WATCH_NETWORK_BT_DISCOVERABLE;
	network_status.last_error = reason;
	network_status.pan_available = false;
	network_status.bnep_psm = 0;
	network_status.bnep_version = 0;
	network_status.peer[0] = '\0';
	k_mutex_unlock(&network_lock);
	LOG_INF("Bluetooth Classic disconnected: peer=%s reason=0x%02x bonded=%u "
		"user_disconnect=%u", peer, reason, bt_br_bond_exists(info.br.dst),
		reconnect_suppressed);
	(void)k_work_reschedule(&restore_br_scan_work, K_MSEC(250));
	if (!reconnect_suppressed && bt_br_bond_exists(&last_peer)) {
		(void)k_work_reschedule(&reconnect_br_work, K_SECONDS(2));
	} else if (reconnect_suppressed) {
		LOG_INF("Bluetooth Classic user disconnect honored; waiting for phone reconnect");
	}
}

static void security_changed(struct bt_conn *conn, bt_security_t level,
			     enum bt_security_err err)
{
	int connect_err;
	const bt_addr_t *peer = bt_conn_get_dst_br(conn);
	char addr[BT_ADDR_STR_LEN];

	bt_addr_to_str(peer, addr, sizeof(addr));
	LOG_INF("Bluetooth Classic security: peer=%s level=%u err=%u bonded=%u",
		addr, level, err, bt_br_bond_exists(peer));
	if (err == BT_SECURITY_ERR_SUCCESS && level >= BT_SECURITY_L2 &&
	    bt_br_bond_exists(peer)) {
		(void)watch_bond_store_save(peer);
	}

	if (pending_bnep_conn != conn) {
		return;
	}

	LOG_INF("Bluetooth PAN: BR/EDR security changed: level=%u err=%u", level, err);
	if (err == BT_SECURITY_ERR_PIN_OR_KEY_MISSING ||
	    err == BT_SECURITY_ERR_KEY_REJECTED) {
		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.last_error = -(int)err;
		k_mutex_unlock(&network_lock);
		clear_pending_bnep();
		LOG_WRN("Bluetooth Classic peer rejected the saved key; clearing stale local bond");
		(void)bt_br_unpair(peer);
		last_peer_valid = false;
		return;
	}
	if (err != BT_SECURITY_ERR_SUCCESS || level < BT_SECURITY_L2) {
		/* HarmonyOS may report a transient level-1/unspecified result while
		 * HFP is still completing link encryption, followed by level 2 success.
		 * Keep the discovered NAP request alive for that successful callback.
		 */
		LOG_WRN("Bluetooth PAN: security not ready yet; retaining pending NAP "
			"request (level=%u err=%u)", level, err);
		return;
	}

	connect_err = bnep_connect(conn, pending_bnep_psm);
	clear_pending_bnep();
	if (connect_err != 0) {
		LOG_ERR("Bluetooth PAN: secure BNEP L2CAP connect failed: %d", connect_err);
		k_mutex_lock(&network_lock, K_FOREVER);
		network_status.last_error = connect_err;
		k_mutex_unlock(&network_lock);
	}
}

static void pairing_complete(struct bt_conn *conn, bool bonded)
{
	const bt_addr_t *peer = bt_conn_get_dst_br(conn);
	char addr[BT_ADDR_STR_LEN];

	bt_addr_to_str(peer, addr, sizeof(addr));
	LOG_INF("Bluetooth Classic pairing complete: peer=%s bonded=%u bond_exists=%u",
		addr, bonded, bt_br_bond_exists(peer));
	bt_addr_copy(&last_peer, peer);
	last_peer_valid = true;
	log_br_bond_state("pairing-complete", peer);
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason)
{
	const bt_addr_t *peer = bt_conn_get_dst_br(conn);
	char addr[BT_ADDR_STR_LEN];

	bt_addr_to_str(peer, addr, sizeof(addr));
	LOG_ERR("Bluetooth Classic pairing failed: peer=%s reason=%u bond_exists=%u",
		addr, reason, bt_br_bond_exists(peer));
}

static void br_bond_deleted(const bt_addr_t *peer)
{
	char addr[BT_ADDR_STR_LEN];

	bt_addr_to_str(peer, addr, sizeof(addr));
	LOG_INF("Bluetooth Classic bond deleted: peer=%s", addr);
	(void)watch_bond_store_delete(peer);
	if (last_peer_valid && bt_addr_cmp(peer, &last_peer) == 0) {
		last_peer_valid = false;
	}
	log_br_bond_state("bond-deleted", peer);
}

static struct bt_conn_auth_info_cb network_auth_info_callbacks = {
	.pairing_complete = pairing_complete,
	.pairing_failed = pairing_failed,
	.br_bond_deleted = br_bond_deleted,
};

BT_CONN_CB_DEFINE(network_conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
};

static void bluetooth_ready(int err)
{
	bt_addr_le_t identities[1];
	size_t identity_count = ARRAY_SIZE(identities);
	uint32_t cod;

	if (err != 0) {
		LOG_ERR("SF32LB Bluetooth controller initialization failed: %d", err);
		set_status(WATCH_NETWORK_ERROR, err);
		return;
	}

#if defined(CONFIG_BT_SETTINGS)
	err = settings_load();
	if (err != 0) {
		LOG_WRN("Bluetooth bond settings load failed: %d", err);
	}
#endif
	(void)watch_bond_store_load();
	bt_br_foreach_bond(remember_br_bond, NULL);
	log_br_bond_state("bluetooth-ready", last_peer_valid ? &last_peer : NULL);

	bt_id_get(identities, &identity_count);
	if (identity_count > 0U) {
		bt_addr_to_ethernet(&identities[0].a, bnep_net.local_addr);
		if (bnep_net.iface != NULL) {
			net_if_set_link_addr(bnep_net.iface, bnep_net.local_addr,
					     sizeof(bnep_net.local_addr), NET_LINK_ETHERNET);
		}
	}

	err = bt_sdp_register_service(&panu_sdp_record);
	if (err != 0) {
		LOG_ERR("Bluetooth PAN: local PANU SDP registration failed: %d", err);
		set_status(WATCH_NETWORK_ERROR, err);
		return;
	}
	LOG_INF("Bluetooth PAN: local PANU SDP service registered");

	err = configure_br_scan(false);
	if (err != 0) {
		LOG_ERR("Bluetooth Classic scan enable failed: %d", err);
		set_status(WATCH_NETWORK_ERROR, err);
		return;
	}

	set_status(WATCH_NETWORK_BT_DISCOVERABLE, 0);
	(void)bt_br_set_class_of_device(WATCH_COD_WRISTWATCH_AUDIO_NETWORKING);
	if (bt_br_get_class_of_device(&cod) == 0) {
		LOG_INF("Bluetooth Classic ready: name=SF32LB52J-Watch class=0x%06x "
			"(wearable/wristwatch) connectable=1 discoverable=1", cod);
	} else {
		LOG_WRN("Bluetooth Classic ready, but Class of Device readback failed");
	}
	if (last_peer_valid) {
		(void)k_work_reschedule(&reconnect_br_work, K_SECONDS(2));
	}
}

int watch_network_init(void)
{
	int ret;

	k_mutex_lock(&network_lock, K_FOREVER);
	network_status = (struct watch_network_status) {
		.state = WATCH_NETWORK_STARTING,
		.pan_available = false,
	};
	k_mutex_unlock(&network_lock);

	net_mgmt_init_event_callback(&ipv4_mgmt_cb, ipv4_event_handler,
				     NET_EVENT_IPV4_DHCP_BOUND);
	net_mgmt_add_event_callback(&ipv4_mgmt_cb);
	k_thread_create(&network_service_thread, network_service_stack,
			K_THREAD_STACK_SIZEOF(network_service_stack), network_service_entry,
			NULL, NULL, NULL, 7, 0, K_NO_WAIT);
	k_thread_name_set(&network_service_thread, "pan_services");

#if defined(CONFIG_BT_SETTINGS)
	ret = settings_subsys_init();
	if (ret != 0) {
		LOG_WRN("Bluetooth bond settings backend unavailable: %d", ret);
	}
#endif

	ret = bt_conn_auth_info_cb_register(&network_auth_info_callbacks);
	if (ret != 0) {
		LOG_ERR("Bluetooth authentication diagnostics registration failed: %d", ret);
		set_status(WATCH_NETWORK_ERROR, ret);
		return ret;
	}

	ret = bt_hfp_hf_register(&hfp_callbacks);
	if (ret != 0) {
		LOG_ERR("Bluetooth HFP registration failed: %d", ret);
		set_status(WATCH_NETWORK_ERROR, ret);
		return ret;
	}
	LOG_INF("Bluetooth HFP: Hands-Free profile registered independently of PAN");

	ret = bt_enable(bluetooth_ready);
	if (ret != 0) {
		set_status(WATCH_NETWORK_ERROR, ret);
	}
	return ret;
}

void watch_network_get_status(struct watch_network_status *status)
{
	if (status == NULL) {
		return;
	}
	k_mutex_lock(&network_lock, K_FOREVER);
	*status = network_status;
	k_mutex_unlock(&network_lock);
}
