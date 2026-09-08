/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SiFli's Opus fork includes rtconfig.h unconditionally even when built for
 * its RT-Thread-free ACPU path.  The codec itself needs no definitions from
 * that header in this configuration; this shim keeps the vendored SDK source
 * usable from Zephyr without modifying the SDK checkout.
 */
#ifndef MIC_PAN_OPUS_RTCONFIG_H_
#define MIC_PAN_OPUS_RTCONFIG_H_

#endif
