#pragma once
#include <stdint.h>
void link_init(void);
void link_poll(void);
int  link_stream_pop(uint8_t *rep64, int itf);   /* the slots s with s % DONGLE_NIF == itf */
int  link_cmd(const uint8_t *in, uint8_t *d, uint8_t *st);
void link_rssi_scan(uint8_t first, uint8_t *out, int n);
void link_set_idle_hook(void (*f)(void));
int  link_led(void);                             /* -1: main role (main.c's pattern); repeater: 0 looking for a main, 1 attached, 2 relaying, 3 weak signal to the main */
/* Repeater: a command its main relayed (DML_NEED_F_CMD), taken once: its length (0: none). main.c runs it as a USB
   command and hands the reply back with link_remote_reply, which goes to the main in a later SREP. */
int  link_remote_take(uint8_t *in64);
void link_remote_reply(const uint8_t *reply, int n);
