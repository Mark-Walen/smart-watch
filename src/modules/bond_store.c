/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/bond_store.h>

#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <zephyr/cache.h>
#include <zephyr/irq.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#include <register.h>

LOG_MODULE_REGISTER(watch_bond_store, LOG_LEVEL_INF);

/* Two alternating sectors make an update resilient to reset during erase/write. */
#define BOND_SLOT0_ADDR 0x12ffe000UL
#define BOND_SLOT1_ADDR 0x12fff000UL
#define BOND_SECTOR_SIZE 4096U
#define BOND_MAGIC 0x424f4e44UL
#define BOND_VERSION 1U
#define BOND_VALID 1U
#define QSPI_WAIT_LIMIT 100000000UL

#define MPI_REG(member) (MPI2_BASE + offsetof(MPI_TypeDef, member))
#define CCR_IMODE_SINGLE FIELD_PREP(MPI_CCR1_IMODE_Msk, 1U)
#define CCR_ADMODE_SINGLE FIELD_PREP(MPI_CCR1_ADMODE_Msk, 1U)
#define CCR_ADSIZE_3 FIELD_PREP(MPI_CCR1_ADSIZE_Msk, 2U)
#define CCR_DMODE_SINGLE FIELD_PREP(MPI_CCR1_DMODE_Msk, 1U)
#define CCR_FMODE_WRITE FIELD_PREP(MPI_CCR1_FMODE_Msk, 1U)
#define CCR_RDSR (CCR_IMODE_SINGLE | CCR_DMODE_SINGLE)
#define CCR_PP (CCR_IMODE_SINGLE | CCR_ADMODE_SINGLE | CCR_ADSIZE_3 | \
		CCR_DMODE_SINGLE | CCR_FMODE_WRITE)
#define CCR_SE (CCR_IMODE_SINGLE | CCR_ADMODE_SINGLE | CCR_ADSIZE_3)

#define NOR_CMD_WREN 0x06U
#define NOR_CMD_RDSR 0x05U
#define NOR_CMD_PP 0x02U
#define NOR_CMD_SE 0x20U

/* Private Zephyr host type. Keep this mirror synchronized with host/keys.h. */
struct watch_link_key {
	bt_addr_t addr;
	uint8_t enc_key_size;
	uint8_t storage_start[0] __aligned(sizeof(void *));
	uint8_t flags;
	uint8_t val[16];
};

extern struct watch_link_key *bt_keys_get_link_key(const bt_addr_t *addr);
extern struct watch_link_key *bt_keys_find_link_key(const bt_addr_t *addr);

struct bond_record {
	uint32_t magic;
	uint32_t sequence;
	uint8_t version;
	uint8_t valid;
	uint8_t enc_key_size;
	uint8_t flags;
	bt_addr_t addr;
	uint8_t key[16];
	uint32_t crc;
} __packed;

static uint32_t bond_crc(const struct bond_record *record)
{
	return crc32_ieee((const uint8_t *)record, offsetof(struct bond_record, crc));
}

static bool bond_record_valid(const struct bond_record *record)
{
	return record->magic == BOND_MAGIC && record->version == BOND_VERSION &&
		record->valid == BOND_VALID && record->crc == bond_crc(record);
}

static const struct bond_record *newest_record(void)
{
	const struct bond_record *slot0 = (const void *)BOND_SLOT0_ADDR;
	const struct bond_record *slot1 = (const void *)BOND_SLOT1_ADDR;
	bool valid0 = bond_record_valid(slot0);
	bool valid1 = bond_record_valid(slot1);

	if (!valid0) {
		return valid1 ? slot1 : NULL;
	}
	if (!valid1) {
		return slot0;
	}
	return (int32_t)(slot1->sequence - slot0->sequence) > 0 ? slot1 : slot0;
}

static __ramfunc int qspi_wait_bit(uintptr_t reg, uint32_t bit)
{
	uint32_t remaining = QSPI_WAIT_LIMIT;

	while ((sys_read32(reg) & bit) == 0U) {
		if (--remaining == 0U) {
			return -ETIMEDOUT;
		}
	}
	return 0;
}

static __ramfunc int qspi_command(uint8_t command)
{
	sys_write32(CCR_IMODE_SINGLE, MPI_REG(CCR1));
	sys_write32(command, MPI_REG(CMDR1));
	if (qspi_wait_bit(MPI_REG(SR), MPI_SR_TCF) != 0) {
		return -ETIMEDOUT;
	}
	sys_write32(MPI_SCR_TCFC, MPI_REG(SCR));
	return 0;
}

static __ramfunc int qspi_modify_wait(uint8_t command, uint32_t ccr, uint32_t offset)
{
	uint32_t cr;
	int err;

	err = qspi_command(NOR_CMD_WREN);
	if (err != 0) {
		return err;
	}

	sys_write32(CCR_RDSR, MPI_REG(CCR2));
	sys_write32(NOR_CMD_RDSR, MPI_REG(CMDR2));
	sys_write32(0U, MPI_REG(DLR2));
	sys_write32(1U, MPI_REG(SMKR));
	sys_write32(0U, MPI_REG(SMR));

	cr = sys_read32(MPI_REG(CR));
	cr |= MPI_CR_CMD2E | MPI_CR_SME2;
	sys_write32(cr, MPI_REG(CR));
	sys_write32(offset, MPI_REG(AR1));
	sys_write32(ccr, MPI_REG(CCR1));
	sys_write32(command, MPI_REG(CMDR1));
	err = qspi_wait_bit(MPI_REG(SR), MPI_SR_SMF);
	sys_write32(MPI_SCR_SMFC | MPI_SCR_TCFC, MPI_REG(SCR));
	cr &= ~(MPI_CR_CMD2E | MPI_CR_SME2);
	sys_write32(cr, MPI_REG(CR));
	return err;
}

static __ramfunc int qspi_erase_sector(uint32_t absolute_addr)
{
	return qspi_modify_wait(NOR_CMD_SE, CCR_SE, absolute_addr - 0x12000000UL);
}

static __ramfunc int qspi_write_record(uint32_t absolute_addr,
				       const struct bond_record *record)
{
	const uint8_t *bytes = (const uint8_t *)record;
	uint32_t length = sizeof(*record);

	sys_write32(FIELD_PREP(MPI_DLR1_DLEN_Msk, length - 1U), MPI_REG(DLR1));
	for (uint32_t i = 0U; i < length; i += 4U) {
		uint32_t word = 0U;
		uint32_t chunk = MIN(4U, length - i);

		for (uint32_t j = 0U; j < chunk; j++) {
			word |= (uint32_t)bytes[i + j] << (8U * j);
		}
		sys_write32(word, MPI_REG(DR));
	}
	return qspi_modify_wait(NOR_CMD_PP, CCR_PP, absolute_addr - 0x12000000UL);
}

static int write_record(uint32_t address, const struct bond_record *record)
{
	unsigned int irq_key;
	int err;

	irq_key = irq_lock();
	err = qspi_erase_sector(address);
	if (err == 0) {
		err = qspi_write_record(address, record);
	}
	irq_unlock(irq_key);
	sys_cache_data_invd_range((void *)address, BOND_SECTOR_SIZE);
	return err;
}

int watch_bond_store_load(void)
{
	const struct bond_record *record = newest_record();
	struct watch_link_key *link_key;
	char peer[BT_ADDR_STR_LEN];

	if (record == NULL || record->valid != BOND_VALID) {
		LOG_INF("No persistent BR/EDR bond found");
		return -ENOENT;
	}

	link_key = bt_keys_get_link_key(&record->addr);
	if (link_key == NULL) {
		return -ENOMEM;
	}
	link_key->enc_key_size = record->enc_key_size;
	link_key->flags = record->flags;
	memcpy(link_key->val, record->key, sizeof(link_key->val));
	bt_addr_to_str(&record->addr, peer, sizeof(peer));
	LOG_INF("Restored persistent BR/EDR bond: peer=%s sequence=%u", peer,
		record->sequence);
	return 0;
}

int watch_bond_store_save(const bt_addr_t *peer)
{
	const struct bond_record *current = newest_record();
	struct watch_link_key *link_key = bt_keys_find_link_key(peer);
	struct bond_record record = {0};
	uint32_t target;
	char addr[BT_ADDR_STR_LEN];
	int err;

	if (link_key == NULL || link_key->enc_key_size == 0U) {
		return -ENOENT;
	}
	record.magic = BOND_MAGIC;
	record.sequence = current != NULL ? current->sequence + 1U : 1U;
	record.version = BOND_VERSION;
	record.valid = BOND_VALID;
	record.enc_key_size = link_key->enc_key_size;
	record.flags = link_key->flags;
	bt_addr_copy(&record.addr, &link_key->addr);
	memcpy(record.key, link_key->val, sizeof(record.key));
	record.crc = bond_crc(&record);
	if (current != NULL && current->valid == BOND_VALID &&
	    bt_addr_cmp(&current->addr, &record.addr) == 0 &&
	    current->enc_key_size == record.enc_key_size && current->flags == record.flags &&
	    memcmp(current->key, record.key, sizeof(record.key)) == 0) {
		return 0;
	}
	target = current == (const void *)BOND_SLOT0_ADDR ? BOND_SLOT1_ADDR : BOND_SLOT0_ADDR;
	err = write_record(target, &record);
	bt_addr_to_str(peer, addr, sizeof(addr));
	if (err == 0) {
		LOG_INF("Saved persistent BR/EDR bond: peer=%s sequence=%u", addr,
			record.sequence);
	} else {
		LOG_ERR("Persistent BR/EDR bond save failed: peer=%s err=%d", addr, err);
	}
	return err;
}

int watch_bond_store_delete(const bt_addr_t *peer)
{
	const struct bond_record *current = newest_record();
	struct bond_record record = {0};
	uint32_t target;

	ARG_UNUSED(peer);
	record.magic = BOND_MAGIC;
	record.sequence = current != NULL ? current->sequence + 1U : 1U;
	record.version = BOND_VERSION;
	record.crc = bond_crc(&record);
	target = current == (const void *)BOND_SLOT0_ADDR ? BOND_SLOT1_ADDR : BOND_SLOT0_ADDR;
	return write_record(target, &record);
}
