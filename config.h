#ifndef GREENHOUSE_CONFIG_H
#define GREENHOUSE_CONFIG_H

/* External crystal fitted to the PIC16F877A. Supported: 8 or 16 MHz. */
#ifndef PIC16F877A_CLOCK_HZ
#define PIC16F877A_CLOCK_HZ 16000000UL
#endif

/* Both the A7680C UART and the PIC must use this baud rate. */
#define MODEM_BAUD 9600UL

/* Firebase Realtime Database: SERVER_URL is the database URL, for example
 * https://<project>-default-rtdb.asia-southeast1.firebasedatabase.app
 * DEVICE_TOKEN is the secret path segment under /gh/. Set by build-4g.ps1. */
#ifndef ENABLE_NETWORK
#define ENABLE_NETWORK 0
#endif
#ifndef ENABLE_TLS
#define ENABLE_TLS 0
#endif
#ifndef SERVER_URL
#define SERVER_URL ""
#endif
#ifndef DEVICE_TOKEN
#define DEVICE_TOKEN ""
#endif
/* Seconds between exchanges. Each exchange is two HTTPS requests. */
#ifndef POLL_SECONDS
#define POLL_SECONDS 10u
#endif
#ifndef SIM_APN
#define SIM_APN ""
#endif

/* Temperatures in tenths of a degree Celsius. */
#define FAN_ON_TEMP  320
#define FAN_OFF_TEMP 300
#define MIST_AUTO    0
#define MIST_ON_TEMP  350
#define MIST_OFF_TEMP 330

/* RD0 and RD1 are reserved for an optional external two-channel driver. */
#ifndef LOAD_DRIVER_ENABLED
#define LOAD_DRIVER_ENABLED 0
#endif
#define FAN_ACTIVE_HIGH     1
#define MIST_ACTIVE_HIGH    1

#endif
