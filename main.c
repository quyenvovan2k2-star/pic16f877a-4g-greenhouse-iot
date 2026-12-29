#include <xc.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "config.h"

#if defined(__16F877A)
#define _XTAL_FREQ PIC16F877A_CLOCK_HZ
#if _XTAL_FREQ != 8000000UL && _XTAL_FREQ != 16000000UL
#error PIC16F877A_CLOCK_HZ must be 8000000UL or 16000000UL
#endif
#define UART_DIV ((_XTAL_FREQ + 8UL * MODEM_BAUD) / (16UL * MODEM_BAUD) - 1UL)
#if UART_DIV > 255u
#error MODEM_BAUD is too low for the PIC16F877A UART divider
#endif
#pragma config FOSC = HS, WDTE = OFF, PWRTE = ON, BOREN = ON, LVP = OFF
#pragma config CP = OFF, CPD = OFF, WRT = OFF, DEBUG = OFF
#elif defined(__16F887)
#define _XTAL_FREQ 8000000UL
#define UART_DIV ((_XTAL_FREQ + 2UL * MODEM_BAUD) / (4UL * MODEM_BAUD) - 1UL)
#pragma config FOSC = INTRC_NOCLKOUT, WDTE = OFF, PWRTE = ON, MCLRE = ON
#pragma config CP = OFF, CPD = OFF, BOREN = ON, IESO = OFF, FCMEN = OFF, LVP = OFF
#pragma config BOR4V = BOR40V, WRT = OFF
#else
#error Select PIC16F877A or PIC16F887 in the XC8 project
#endif

#define RX_MASK 63u
#define REMOTE_LEASE 6000u /* 60 s, in 10 ms ticks */
#define LCD_RS 0x04u
#define LCD_E  0x08u

static volatile uint16_t ticks;
static volatile uint8_t rx_head, rx_tail;
static volatile bool rx_fault;
static volatile uint8_t rx_queue[RX_MASK + 1u];
#if ENABLE_NETWORK
#if ENABLE_TLS
#ifndef TLS_VERIFY_SERVER
#define TLS_VERIFY_SERVER 1
#endif
#include "tls-ca.inc"
static bool cert_present;
#endif
static char at_line[40];
static uint8_t line_length;
static bool line_clipped;
static uint16_t modem_since, modem_limit;
static enum {
    MODEM_IDLE, WAIT_AT, WAIT_ECHO, WAIT_SIM, WAIT_TERM, WAIT_APN, WAIT_INIT,
    WAIT_CERT_LIST, WAIT_CERT_PROMPT, WAIT_CERT_WRITE, WAIT_TLS_VERSION,
    WAIT_TLS_AUTH, WAIT_TLS_CA, WAIT_TLS_SNI, WAIT_TLS_BIND, WAIT_CONTENT,
    WAIT_URL, WAIT_ACTION_OK, WAIT_ACTION, WAIT_READ_OK, WAIT_HEADER,
    WAIT_BODY, WAIT_DATA_PROMPT, WAIT_TRAILER, WAIT_POLL,
    WAIT_ATTACH, WAIT_NTP_SET, WAIT_NTP_OK, WAIT_NTP_RESULT,
    WAIT_DATA_OK, WAIT_POST_OK, WAIT_POST, WAIT_CMD_URL
} modem_state;
/* Firebase Realtime Database REST paths, keyed by the device token. */
#define STATE_URL SERVER_URL "/gh/" DEVICE_TOKEN "/state.json?x-http-method-override=PUT&print=silent"
#define CMD_URL   SERVER_URL "/gh/" DEVICE_TOKEN "/cmd.json"
#define BODY_T    "{\"t\":"
#define BODY_F    ",\"f\":"
#define BODY_M    ",\"m\":"
#define BODY_H    ",\"h\":"
#define BODY_END  ",\"ts\":{\".sv\":\"timestamp\"}}"
static char cmd_body[4];
static uint8_t cmd_length;
/* Shown on the LCD after a failed exchange: HTTP status or the step number. */
static uint16_t fail_code;
static uint8_t fail_step;
static bool attached;
#if ENABLE_TLS
static bool time_synced;
#endif
static enum {
    NET_CHECK_MODEM, NET_MODEM_ERROR, NET_SIM_ERROR,
    NET_CONNECTING, NET_CONNECT_ERROR, NET_CONNECTED
} net_status;
static bool sim_ready;
#endif
static uint8_t lcd_port;
static uint16_t sample_start, lcd_updated, command_at;
static uint16_t heartbeat_updated;
static bool heartbeat_on;
static int16_t temp10;
static bool converting, sensor_ok, fan_on, mist_on;
static bool fan_auto;
#if MIST_AUTO
static bool mist_auto;
#endif
static char fan_mode = 'A', mist_mode = 'A';

void __interrupt() interrupt_handler(void)
{
    if (PIR1bits.TMR2IF) {
        PIR1bits.TMR2IF = 0;
        ++ticks;
    }
    if (PIR1bits.RCIF) {
        if (RCSTAbits.OERR) {
            RCSTAbits.CREN = 0;
            RCSTAbits.CREN = 1;
            rx_fault = true;
        } else {
            bool framing_error = RCSTAbits.FERR;
            uint8_t byte = RCREG;
            uint8_t next = (rx_head + 1u) & RX_MASK;
            if (framing_error || next == rx_tail) {
                rx_fault = true;
            } else {
                rx_queue[rx_head] = byte;
                rx_head = next;
            }
        }
    }
}

static uint16_t clock_now(void)
{
    INTCONbits.GIE = 0;
    uint16_t now = ticks;
    INTCONbits.GIE = 1;
    return now;
}

static void lcd_nibble(uint8_t nibble)
{
    /* LCD D4..D7 connect to RB7..RB4 in reverse order. */
    lcd_port = (uint8_t)((lcd_port & LCD_RS) |
                         ((nibble & 1u) << 7) | ((nibble & 2u) << 5) |
                         ((nibble & 4u) << 3) | ((nibble & 8u) << 1));
    PORTB = lcd_port;
    PORTB = lcd_port | LCD_E;
    __delay_us(2);
    PORTB = lcd_port;
}

static void lcd_byte(uint8_t byte, bool data)
{
    lcd_port = data ? LCD_RS : 0;
    lcd_nibble(byte >> 4);
    lcd_nibble(byte & 15u);
    __delay_us(50);
}

static void lcd_text(const char *text)
{
    while (*text) lcd_byte((uint8_t)*text++, true);
}

static void lcd_init(void)
{
    __delay_ms(40);
    lcd_nibble(3);
    __delay_ms(5);
    lcd_nibble(3);
    __delay_us(150);
    lcd_nibble(3);
    __delay_us(150);
    lcd_nibble(2);
    __delay_us(150);
    lcd_byte(0x28, false);
    lcd_byte(0x0C, false);
    lcd_byte(0x06, false);
    lcd_byte(0x01, false);
    __delay_ms(2);
}

static bool ow_reset(void)
{
    if (!PORTAbits.RA0) return false;
    TRISAbits.TRISA0 = 0;
    __delay_us(500);
    INTCONbits.GIE = 0;
    TRISAbits.TRISA0 = 1;
    __delay_us(68);
    bool found = !PORTAbits.RA0;
    INTCONbits.GIE = 1;
    __delay_us(420);
    return found && PORTAbits.RA0;
}

static void ow_write(uint8_t byte)
{
    for (uint8_t i = 0; i < 8u; ++i) {
        INTCONbits.GIE = 0;
        TRISAbits.TRISA0 = 0;
        if (byte & 1u) {
            __delay_us(4);
            TRISAbits.TRISA0 = 1;
            INTCONbits.GIE = 1;
            __delay_us(64);
        } else {
            __delay_us(62);
            TRISAbits.TRISA0 = 1;
            INTCONbits.GIE = 1;
            __delay_us(5);
        }
        byte >>= 1;
    }
}

static uint8_t ow_read(void)
{
    uint8_t byte = 0;
    for (uint8_t i = 0; i < 8u; ++i) {
        byte >>= 1;
        INTCONbits.GIE = 0;
        TRISAbits.TRISA0 = 0;
        __delay_us(2);
        TRISAbits.TRISA0 = 1;
        __delay_us(8);
        bool bit = PORTAbits.RA0;
        INTCONbits.GIE = 1;
        if (bit) byte |= 0x80u;
        __delay_us(54);
    }
    return byte;
}

static bool read_temperature(void)
{
    uint8_t data[9], crc = 0;
    if (!ow_reset()) return false;
    ow_write(0xCC); /* Skip ROM, exactly one sensor on DQ. */
    ow_write(0xBE);
    for (uint8_t i = 0; i < sizeof(data); ++i) {
        data[i] = ow_read();
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8u; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0x8Cu : 0u);
        }
    }
    if (crc || (data[4] & 0x9Fu) != 0x1Fu) return false;
    int16_t raw = (int16_t)(((uint16_t)data[1] << 8) | data[0]);
    if (raw < -880 || raw > 2000) return false;
    temp10 = (int16_t)((raw * 5 + (raw < 0 ? -4 : 4)) / 8);
    return true;
}

static void sensor_service(uint16_t now)
{
    uint16_t elapsed = (uint16_t)(now - sample_start);
    if (converting && elapsed >= 80u) {
        converting = false;
        sensor_ok = read_temperature();
    }
    if (elapsed >= 200u) {
        sample_start = now;
        if (ow_reset()) {
            ow_write(0xCC);
            ow_write(0x44);
            converting = true;
        } else {
            sensor_ok = false;
        }
    }
}

static void update_outputs(uint16_t now)
{
    if ((uint16_t)(now - command_at) >= REMOTE_LEASE) {
        fan_mode = mist_mode = 'A';
    }
    /* Computed even without a load driver so the LCD can show the result. */
    fan_auto = sensor_ok && (temp10 >= (fan_auto ? FAN_OFF_TEMP + 1 : FAN_ON_TEMP));
    fan_on = sensor_ok && (fan_mode == 'A' ? fan_auto : fan_mode == '1');
#if MIST_AUTO
    mist_auto = sensor_ok && (temp10 >= (mist_auto ? MIST_OFF_TEMP + 1 : MIST_ON_TEMP));
    mist_on = sensor_ok && (mist_mode == 'A' ? mist_auto : mist_mode == '1');
#else
    mist_on = sensor_ok && mist_mode == '1';
#endif
#if LOAD_DRIVER_ENABLED
    PORTD = ((fan_on == FAN_ACTIVE_HIGH) ? 1u : 0u) |
            ((mist_on == MIST_ACTIVE_HIGH) ? 2u : 0u);
#endif
}

/* Format without printf so the buffers and code fit the PIC. */
static void format_number(char *out, int16_t number, bool decimal)
{
    char reverse[5];
    uint8_t n = 0;
    if (number < 0) {
        *out++ = '-';
        number = -number;
    }
    uint16_t magnitude = (uint16_t)number;
    do {
        reverse[n++] = (char)('0' + magnitude % 10u);
        magnitude /= 10u;
    } while (magnitude || (decimal && n < 2u));
    while (n) {
        if (decimal && n == 1u) *out++ = '.';
        *out++ = reverse[--n];
    }
    *out = '\0';
}

/* "BAT AUTO " style: output state, then automatic or remote control. */
static void load_status(bool on, char mode)
{
    lcd_text(on ? "BAT " : "TAT ");
    lcd_text(mode == 'A' ? "AUTO " : "TU XA");
}

static void local_service(void)
{
    uint16_t now = clock_now();
    if ((uint16_t)(now - heartbeat_updated) >= 50u) {
        heartbeat_updated = now;
        heartbeat_on = !heartbeat_on;
        PORTCbits.RC0 = heartbeat_on;
    }
    sensor_service(now);
    update_outputs(now);
    if ((uint16_t)(now - lcd_updated) < 50u) return;
    lcd_updated = now;

    lcd_byte(0x80, false);
    if (sensor_ok) {
        char value[8];
        lcd_text("T=");
        format_number(value, temp10, true);
        lcd_text(value);
        lcd_text(temp10 >= FAN_ON_TEMP ? " C CAO" : " C    ");
        for (uint8_t n = (uint8_t)strlen(value) + 8u; n < 16u; ++n) lcd_byte(' ', true);
    } else {
        lcd_text("LOI CAM BIEN    ");
    }
    lcd_byte(0xC0, false);
    /* Line 2 rotates every 2 s: network, fan, mist. */
    switch ((uint8_t)((now / 200u) % 3u)) {
    case 1:
        lcd_text("QUAT:  ");
        load_status(fan_on, fan_mode);
        return;
    case 2:
        lcd_text("TAO AM:");
        load_status(mist_on, mist_mode);
        return;
    default:
        break;
    }
#if ENABLE_NETWORK
    switch (net_status) {
    case NET_CHECK_MODEM:   lcd_text("KIEM TRA MODEM  "); break;
    case NET_MODEM_ERROR:   lcd_text("LOI UART MODEM  "); break;
    case NET_SIM_ERROR:     lcd_text("KIEM TRA SIM    "); break;
    case NET_CONNECTING:    lcd_text("DANG KET NOI 4G "); break;
    case NET_CONNECT_ERROR:
        if (fail_step == (uint8_t)WAIT_ATTACH) {
            lcd_text("KHONG CO SONG 4G");
        } else {
            char value[8];
            uint8_t n;
            lcd_text(fail_code ? "LOI 4G HTTP " : "LOI 4G BUOC ");
            format_number(value, (int16_t)(fail_code ? fail_code : fail_step), false);
            lcd_text(value);
            for (n = (uint8_t)strlen(value) + 12u; n < 16u; ++n) lcd_byte(' ', true);
        }
        break;
    case NET_CONNECTED:     lcd_text("NET:OK          "); break;
    }
#else
    lcd_text("4G CHUA BAT     ");
#endif
}

#if ENABLE_NETWORK
static void uart_put(char byte)
{
    while (!PIR1bits.TXIF) {}
    TXREG = (uint8_t)byte;
}

static void uart_text(const char *text)
{
    while (*text) uart_put(*text++);
}

static void command(const char *text)
{
    uart_text(text);
    uart_put('\r');
    uart_put('\n');
}

static bool valid_mode(char mode)
{
    return mode == 'A' || mode == '0' || mode == '1';
}

static void send_request(void)
{
    command("AT+HTTPPARA=\"URL\",\"" STATE_URL "\"");
    modem_state = WAIT_URL;
    modem_limit = 500u;
}

static void temperature_token(char *value)
{
    if (sensor_ok) {
        format_number(value, temp10, false);
    } else {
        strcpy(value, "null");
    }
}

static void send_body_length(void)
{
    char value[8], length[8];
    temperature_token(value);
    format_number(length, (int16_t)(sizeof(BODY_T) - 1u + strlen(value) +
                                    sizeof(BODY_F) + sizeof(BODY_M) + sizeof(BODY_H) +
                                    sizeof(BODY_END) - 1u), false);
    uart_text("AT+HTTPDATA=");
    uart_text(length);
    command(",5000");
}

static void send_body(void)
{
    char value[8];
    temperature_token(value);
    uart_text(BODY_T);
    uart_text(value);
    uart_text(BODY_F);
    uart_put(fan_on ? '1' : '0');
    uart_text(BODY_M);
    uart_put(mist_on ? '1' : '0');
    uart_text(BODY_H);
    uart_put(sensor_ok && temp10 >= FAN_ON_TEMP ? '1' : '0');
    uart_text(BODY_END);
}

static uint16_t action_code(void)
{
    const char *p = strchr(at_line, ',');
    uint16_t code = 0;
    if (p) {
        while (*++p >= '0' && *p <= '9' && code < 1000u) {
            code = (uint16_t)(code * 10u + (uint8_t)(*p - '0'));
        }
    }
    return code;
}

static void modem_retry(void)
{
    switch (modem_state) {
    case MODEM_IDLE: break;
    case WAIT_AT:
    case WAIT_ECHO: net_status = NET_MODEM_ERROR; break;
    case WAIT_SIM: net_status = NET_SIM_ERROR; break;
    default:
        net_status = NET_CONNECT_ERROR;
        fail_step = (uint8_t)modem_state;
        fail_code = 0;
        break;
    }
    modem_state = MODEM_IDLE;
    modem_since = clock_now();
    modem_limit = 300u;
    line_length = 0;
    line_clipped = false;
}

static void start_http_term(void)
{
    command("AT+HTTPTERM");
    modem_state = WAIT_TERM;
    modem_limit = 12000u;
}

#if ENABLE_TLS
static bool ntp_step(void)
{
    return modem_state == WAIT_NTP_SET || modem_state == WAIT_NTP_OK ||
           modem_state == WAIT_NTP_RESULT;
}

/* Certificate checks need a real clock; NTP failure is not fatal because
 * the network may already have set the time. */
static void start_cert_check(void)
{
#if TLS_VERIFY_SERVER
    cert_present = false;
    command("AT+CCERTLIST");
    modem_state = WAIT_CERT_LIST;
    modem_limit = 12000u;
#else
    /* Encrypted, but the modem does not check the server certificate. */
    command("AT+CSSLCFG=\"sslversion\",0,4");
    modem_state = WAIT_TLS_VERSION;
    modem_limit = 500u;
#endif
    modem_since = clock_now();
}
#endif

static void modem_line(void)
{
    bool ok = !strcmp(at_line, "OK");
    bool error = !strcmp(at_line, "ERROR") || !strncmp(at_line, "+CME ERROR:", 11);
#if ENABLE_TLS
    if (error && ntp_step()) {
        start_cert_check();
        return;
    }
#endif
    if (error && modem_state != WAIT_TERM) {
        modem_retry();
        return;
    }
    switch (modem_state) {
    case WAIT_AT:
        if (!ok) return;
        command("ATE0");
        modem_state = WAIT_ECHO;
        break;
    case WAIT_ECHO:
        if (!ok) return;
        sim_ready = false;
        command("AT+CPIN?");
        modem_state = WAIT_SIM;
        modem_limit = 500u;
        break;
    case WAIT_SIM:
        if (!strcmp(at_line, "+CPIN: READY") || !strcmp(at_line, "+CPIN:READY")) {
            sim_ready = true;
            return;
        }
        if (!ok) return;
        if (!sim_ready) {
            modem_retry();
            return;
        }
        if (net_status != NET_CONNECT_ERROR) net_status = NET_CONNECTING;
        attached = false;
        command("AT+CGATT?");
        modem_state = WAIT_ATTACH;
        modem_limit = 1000u;
        break;
    case WAIT_ATTACH:
        if (!strcmp(at_line, "+CGATT: 1") || !strcmp(at_line, "+CGATT:1")) {
            attached = true;
            return;
        }
        if (!ok) return;
        if (!attached) {
            modem_retry();
            return;
        }
#if ENABLE_TLS
        if (time_synced) {
            start_cert_check();
            return;
        }
        command("AT+CNTP=\"pool.ntp.org\",28"); /* UTC+7 in quarter hours */
        modem_state = WAIT_NTP_SET;
        modem_limit = 500u;
        break;
    case WAIT_NTP_SET:
        if (!ok) return;
        command("AT+CNTP");
        modem_state = WAIT_NTP_OK;
        modem_limit = 6500u;
        break;
    case WAIT_NTP_OK:
        if (!ok) return;
        modem_state = WAIT_NTP_RESULT;
        break;
    case WAIT_NTP_RESULT:
        if (strncmp(at_line, "+CNTP:", 6)) return;
        time_synced = !strcmp(at_line, "+CNTP: 0") || !strcmp(at_line, "+CNTP:0");
        start_cert_check();
        return;
    case WAIT_CERT_LIST:
        if (!strcmp(at_line, "+CCERTLIST: \"" TLS_CA_NAME "\"")) cert_present = true;
        if (!ok) return;
        if (!cert_present) {
            command("AT+CCERTDOWN=\"" TLS_CA_NAME "\"," TLS_CA_LENGTH);
            modem_state = WAIT_CERT_PROMPT;
            break;
        }
        /* Certificate is already stored on the modem. */
    case WAIT_CERT_WRITE:
        if (!ok) return;
        command("AT+CSSLCFG=\"sslversion\",0,3");
        modem_state = WAIT_TLS_VERSION;
        break;
    case WAIT_TLS_VERSION:
        if (!ok) return;
#if TLS_VERIFY_SERVER
        command("AT+CSSLCFG=\"authmode\",0,1");
        modem_state = WAIT_TLS_AUTH;
        break;
    case WAIT_TLS_AUTH:
        if (!ok) return;
        command("AT+CSSLCFG=\"cacert\",0,\"" TLS_CA_NAME "\"");
        modem_state = WAIT_TLS_CA;
        break;
#else
        command("AT+CSSLCFG=\"authmode\",0,0");
        modem_state = WAIT_TLS_CA;
        break;
#endif
    case WAIT_TLS_CA:
        if (!ok) return;
        command("AT+CSSLCFG=\"enableSNI\",0,1");
        modem_state = WAIT_TLS_SNI;
        break;
    case WAIT_TLS_SNI:
        if (!ok) return;
        start_http_term();
        break;
#else
        start_http_term();
        break;
#endif
    case WAIT_TERM:
        if (!ok && !error) return;
        if (SIM_APN[0]) {
            command("AT+CGDCONT=1,\"IP\",\"" SIM_APN "\"");
            modem_state = WAIT_APN;
            modem_limit = 500u;
            break;
        }
        /* Fall through when the modem already has an APN. */
    case WAIT_APN:
        if (modem_state == WAIT_APN && !ok) return;
        command("AT+HTTPINIT");
        modem_state = WAIT_INIT;
        modem_limit = 12000u;
        break;
    case WAIT_INIT:
        if (!ok) return;
#if ENABLE_TLS
        command("AT+HTTPPARA=\"SSLCFG\",0");
        modem_state = WAIT_TLS_BIND;
        break;
    case WAIT_TLS_BIND:
        if (!ok) return;
#endif
        command("AT+HTTPPARA=\"CONTENT\",\"application/json\"");
        modem_state = WAIT_CONTENT;
        break;
    case WAIT_CONTENT:
        if (!ok) return;
        send_request();
        break;
    case WAIT_URL:
        if (!ok) return;
        send_body_length();
        modem_state = WAIT_DATA_PROMPT;
        break;
    case WAIT_DATA_PROMPT:
        if (strcmp(at_line, "DOWNLOAD")) return;
        send_body();
        modem_state = WAIT_DATA_OK;
        break;
    case WAIT_DATA_OK:
        if (!ok) return;
        command("AT+HTTPACTION=1");
        modem_state = WAIT_POST_OK;
        break;
    case WAIT_POST_OK:
        if (!ok) return;
        modem_state = WAIT_POST;
        modem_limit = 12000u;
        break;
    case WAIT_POST:
        if (strncmp(at_line, "+HTTPACTION:", 12)) return;
        {
            uint16_t code = action_code();
            if (code < 200u || code > 299u) {
                modem_retry();
                fail_code = code;
                return;
            }
        }
        command("AT+HTTPPARA=\"URL\",\"" CMD_URL "\"");
        modem_state = WAIT_CMD_URL;
        modem_limit = 500u;
        break;
    case WAIT_CMD_URL:
        if (!ok) return;
        command("AT+HTTPACTION=0");
        modem_state = WAIT_ACTION_OK;
        break;
    case WAIT_ACTION_OK:
        if (!ok) return;
        modem_state = WAIT_ACTION;
        modem_limit = 12000u;
        break;
    case WAIT_ACTION:
        if (strncmp(at_line, "+HTTPACTION:", 12)) return;
        /* cmd.json is either "A0" with quotes or null: always 4 bytes. */
        if (strcmp(at_line, "+HTTPACTION: 0,200,4") &&
            strcmp(at_line, "+HTTPACTION:0,200,4")) {
            uint16_t code = action_code();
            modem_retry();
            fail_code = code ? code : 1u;
            return;
        }
        command("AT+HTTPREAD=0,4");
        modem_state = WAIT_READ_OK;
        break;
    case WAIT_READ_OK:
        if (!ok) return;
        modem_state = WAIT_HEADER;
        break;
    case WAIT_HEADER:
        if (strcmp(at_line, "+HTTPREAD: 4") && strcmp(at_line, "+HTTPREAD:4")) return;
        cmd_length = 0;
        modem_state = WAIT_BODY;
        modem_limit = 300u;
        break;
    case WAIT_TRAILER:
        if (strcmp(at_line, "+HTTPREAD: 0") && strcmp(at_line, "+HTTPREAD:0")) return;
        if (cmd_body[0] == '"' && cmd_body[3] == '"' &&
            valid_mode(cmd_body[1]) && valid_mode(cmd_body[2])) {
            fan_mode = cmd_body[1];
            mist_mode = cmd_body[2];
        } else if (!strncmp(cmd_body, "null", 4)) {
            fan_mode = mist_mode = 'A';
        } else {
            modem_retry();
            fail_code = 2u;
            return;
        }
        command_at = clock_now();
        net_status = NET_CONNECTED;
        modem_state = WAIT_POLL;
        modem_limit = POLL_SECONDS * 100u;
        break;
    default:
        return;
    }
    modem_since = clock_now();
}

static void modem_service(void)
{
    if (modem_state == MODEM_IDLE) {
        if ((uint16_t)(clock_now() - modem_since) < modem_limit) return;
        INTCONbits.GIE = 0;
        rx_tail = rx_head;
        rx_fault = false;
        INTCONbits.GIE = 1;
        command("AT");
        modem_state = WAIT_AT;
        modem_since = clock_now();
        modem_limit = 100u;
        return;
    }
    if (rx_fault) {
        modem_retry();
        return;
    }
    if ((uint16_t)(clock_now() - modem_since) >= modem_limit) {
        if (modem_state == WAIT_POLL) {
            send_request();
            modem_since = clock_now();
#if ENABLE_TLS
        } else if (ntp_step()) {
            start_cert_check();
#endif
        } else {
            modem_retry();
        }
        return;
    }
    while (rx_tail != rx_head && !rx_fault && modem_state != MODEM_IDLE) {
        char byte = (char)rx_queue[rx_tail];
        rx_tail = (rx_tail + 1u) & RX_MASK;
#if ENABLE_TLS
        if (modem_state == WAIT_CERT_PROMPT && byte == '>') {
            for (uint8_t row = 0; row < sizeof(tls_ca) / sizeof(tls_ca[0]); ++row) {
                uart_text(tls_ca[row]);
            }
            line_length = 0;
            line_clipped = false;
            modem_state = WAIT_CERT_WRITE;
            modem_since = clock_now();
            continue;
        }
#endif
        if (modem_state == WAIT_BODY) {
            cmd_body[cmd_length++] = byte;
            if (cmd_length == sizeof(cmd_body)) modem_state = WAIT_TRAILER;
        } else if (byte == '\n') {
            if (!line_clipped && line_length) {
                at_line[line_length] = '\0';
                modem_line();
            }
            line_length = 0;
            line_clipped = false;
        } else if (byte != '\r') {
            if (line_length < sizeof(at_line) - 1u) at_line[line_length++] = byte;
            else line_clipped = true;
        }
    }
}
#endif

void main(void)
{
#if defined(__16F877A)
    ADCON1 = 0x06u; /* All ADC-capable pins are digital, including RA0. */
    CMCON = 0x07u;
    TRISE = 0x07u; /* Disable parallel slave port so PORTD can drive the loads. */
#else
    OSCCON = 0x71;
    while (!OSCCONbits.HTS) {}
    ANSEL = ANSELH = 0;
#endif
    PORTA = PORTB = PORTC = PORTD = 0;
    TRISA = 0xFFu;
    TRISB = 0x03u;
#if LOAD_DRIVER_ENABLED
    PORTD = (FAN_ACTIVE_HIGH ? 0u : 1u) | (MIST_ACTIVE_HIGH ? 0u : 2u);
    TRISD = 0xFCu;
#endif
    TRISC = 0xFEu; /* RC0 heartbeat output, RC6/RC7 controlled by the UART. */
#if defined(__16F887)
    BAUDCTL = 0x08u; /* BRG16 */
    SPBRGH = (uint8_t)(UART_DIV >> 8);
#endif
    SPBRG = (uint8_t)UART_DIV;
    TXSTA = 0x24u; /* TXEN, BRGH */
    RCSTA = 0x90u; /* SPEN, CREN */
    PR2 = 249;
#if _XTAL_FREQ == 16000000UL
    T2CON = 0x4Eu; /* prescaler 1:16, postscaler 1:10, 10 ms */
#else
    T2CON = 0x26u; /* prescaler 1:16, postscaler 1:5, 10 ms */
#endif
    PIR1bits.TMR2IF = 0;
    PIE1bits.TMR2IE = PIE1bits.RCIE = 1;
    INTCONbits.PEIE = INTCONbits.GIE = 1;
    lcd_init();
    sample_start = (uint16_t)(clock_now() - 200u);

#if ENABLE_NETWORK
    modem_retry();
#endif
    for (;;) {
        local_service();
#if ENABLE_NETWORK
        modem_service();
#endif
    }
}
