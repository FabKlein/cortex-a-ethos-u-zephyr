/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int sds_transport_init(void);
uint32_t sds_transport_epoch(void);
bool sds_transport_connected(uint32_t epoch);
int sds_transport_send(const void *data, size_t size, uint32_t epoch);
int sds_transport_receive(void *data, size_t size, uint32_t epoch, int wait_ms);
int sds_transport_retire(void);
int sds_transport_reconnect(void);
