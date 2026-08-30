/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_NETWORK_H_
#define WATCH_NETWORK_H_

#include <stdbool.h>
#include <stdint.h>

enum watch_network_state {
	WATCH_NETWORK_OFFLINE,
	WATCH_NETWORK_STARTING,
	WATCH_NETWORK_BT_DISCOVERABLE,
	WATCH_NETWORK_BT_CONNECTED,
	WATCH_NETWORK_ONLINE,
	WATCH_NETWORK_ERROR,
};

struct watch_network_status {
	enum watch_network_state state;
	int last_error;
	bool pan_available;
	bool time_synced;
	int64_t unix_time;
	uint16_t bnep_psm;
	uint16_t bnep_version;
	char peer[18];
};

int watch_network_init(void);
void watch_network_get_status(struct watch_network_status *status);

#endif
