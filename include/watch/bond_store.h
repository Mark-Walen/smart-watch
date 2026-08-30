/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_BOND_STORE_H_
#define WATCH_BOND_STORE_H_

#include <zephyr/bluetooth/addr.h>

int watch_bond_store_load(void);
int watch_bond_store_save(const bt_addr_t *peer);
int watch_bond_store_delete(const bt_addr_t *peer);

#endif /* WATCH_BOND_STORE_H_ */
