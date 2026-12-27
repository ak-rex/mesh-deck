#pragma once

#include "core.h"
#include "me.h"

void core_make(mesh_me_t *me, const uint8_t seed[32]);
void core_name(mesh_me_t *me, const char *name);
int core_room(const mesh_me_t *me, bool direct);
bool core_text(mesh_t *m, int channel, uint32_t to, const char *text, int64_t now, char *err, size_t n);
bool core_announce(mesh_t *m, int64_t now);
bool core_next(mesh_t *m, int64_t ms, int64_t now, double duty, me_packet_t *out);
void core_sent(mesh_t *m, uint32_t id, bool ok, int air_ms, int64_t ms);
bool core_own(mesh_t *m, const uint8_t hash[8]);
bool core_acked(mesh_t *m, uint32_t crc);
bool core_private(mesh_t *m, const core_heard_t *k, char *what, size_t wn);
bool core_secret(const mesh_me_t *me, const uint8_t peer[32], uint8_t out[32]);
int core_path_bytes(uint8_t path_len);
int64_t core_stamp(mesh_me_t *me, int64_t now);
uint32_t core_text_ack(const uint8_t *plain, int n, const uint8_t from[32]);
const char *core_type_name(int type);
void core_relay(mesh_t *m, const core_heard_t *k);
void core_looked(mesh_t *m, const core_heard_t *k);
bool core_login(mesh_t *m, const core_heard_t *k, char *what, size_t wn);
bool core_serve(mesh_t *m, const core_heard_t *k, char *what, size_t wn);
bool core_member_ack(mesh_t *m, uint32_t crc);
bool core_post(mesh_t *m, const char *text, int64_t now, char *err, size_t n);
void core_push(mesh_t *m, int64_t now);
