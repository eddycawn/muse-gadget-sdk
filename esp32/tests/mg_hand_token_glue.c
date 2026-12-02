/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/* The settings half of tests/test_mg_hand_token_owner.py: muse_settings.c (over
 * muse_settings_reset_harness.c's NVS) and main/mg_glue.c's set_up_or_unreadable
 * (glue_set_up.inc, taken from the source by the test), on a gadget Link never set
 * up: no marker and no proof key. mg_hand_token_owner_harness.c runs mg_proto on it. */
#define main muse_settings_reset_main
#include "muse_settings_reset_harness.c"
#undef main

#define MG_TOKEN_PROOF_KEY_LEN 32
static bool config_setup_complete_or_unreadable(void) { return false; }
static atomic_bool s_key_unreadable;
static bool proof_key(uint8_t k[MG_TOKEN_PROOF_KEY_LEN]) { memset(k, 0, MG_TOKEN_PROOF_KEY_LEN); return false; }
static void mg_token_proof_wipe(void *p, size_t n) { memset(p, 0, n); }
#include "glue_set_up.inc"

bool glue_set_up(void) { return set_up_or_unreadable(); }
bool glue_settings_start(void) { return muse_settings_init() == ESP_OK; }
void glue_token_observer(void (*cb)(void)) { muse_settings_set_token_observer(cb); }
bool glue_token_set(const char *token) { return muse_settings_set_hatch_token(token, false) == ESP_OK; }
bool glue_token_part(const char *part) { return muse_settings_set_hatch_token(part, true) == ESP_OK; }
bool glue_forget_server(void) { return muse_settings_forget_server(); }
void glue_token_unreadable(bool on) { token_err = on ? ESP_FAIL : 0; }
/* A token in the store before muse_settings_init (a SAFE boot never runs it). */
void glue_token_stored(const char *token) { assert(nvs_set_str(1, "token", token) == ESP_OK); }
