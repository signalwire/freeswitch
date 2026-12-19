/*
 * FreeSWITCH Modular Media Switching Software Library / Soft-Switch Application
 * Copyright (C) 2005-2020, Anthony Minessale II <anthm@freeswitch.org>
 *
 * Version: MPL 1.1
 *
 * The contents of this file are subject to the Mozilla Public License Version
 * 1.1 (the "License"); you may not use this file except in compliance with
 * the License. You may obtain a copy of the License at
 * http://www.mozilla.org/MPL/
 *
 * Software distributed under the License is distributed on an "AS IS" basis,
 * WITHOUT WARRANTY OF ANY KIND, either express or implied. See the License
 * for the specific language governing rights and limitations under the
 * License.
 *
 * The Original Code is FreeSWITCH Modular Media Switching Software Library / Soft-Switch Application
 *
 * The Initial Developer of the Original Code is
 * Anthony Minessale II <anthm@freeswitch.org>
 * Portions created by the Initial Developer are Copyright (C)
 * the Initial Developer. All Rights Reserved.
 *
 * Contributor(s):
 * Chris Rienzo <chris@signalwire.com>
 *
 *
 * switch_core_session.c -- tests sessions
 *
 */
#include <switch.h>
#include <test/switch_test.h>

/* Looks up the session's partner uuid with switch_channel_get_partner_uuid_copy() the given number of times and
   returns the last result. *pool_moved is set when the session pool handed out memory during the lookups.
   The check relies on a 0-byte switch_core_session_alloc() returning the pool's next free address without using it up,
   so the same address comes back until something else is allocated. A debug pool (APR_POOL_DEBUG, enabled by
   --enable-pool-sanitizer) mallocs every allocation separately, so two 0-byte allocations in a row return different
   addresses. The check is skipped then, and *pool_moved stays 0. */
static const char *partner_uuid_copy_repeat(switch_core_session_t *session, char *buf, switch_size_t buflen, int lookups, int *pool_moved)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	void *pool_mark = switch_core_session_alloc(session, 0);
	const char *uuid = NULL;
	int i;

	if (switch_core_session_alloc(session, 0) != pool_mark) {
		pool_mark = NULL;
	}

	for (i = 0; i < lookups; i++) {
		uuid = switch_channel_get_partner_uuid_copy(channel, buf, buflen);
	}

	*pool_moved = pool_mark && switch_core_session_alloc(session, 0) != pool_mark;

	return uuid;
}

#define EXPAND_CB_MAX_VALUES 8

typedef struct {
	int calls;
	char names[EXPAND_CB_MAX_VALUES][64];
	char values[EXPAND_CB_MAX_VALUES][64];
} expand_cb_record_t;

/* Records each name and value it receives and writes the value enclosed in [] */
static switch_status_t expand_bracket_callback(const char *name, const char *value, switch_stream_handle_t *stream, void *user_data)
{
	expand_cb_record_t *rec = (expand_cb_record_t *) user_data;

	if (rec->calls < EXPAND_CB_MAX_VALUES) {
		switch_copy_string(rec->names[rec->calls], name, sizeof(rec->names[0]));
		switch_copy_string(rec->values[rec->calls], value, sizeof(rec->values[0]));
	}

	rec->calls++;

	return stream->write_function(stream, "[%s]", value);
}

/* Writes each value unchanged */
static switch_status_t expand_same_callback(const char *name, const char *value, switch_stream_handle_t *stream, void *user_data)
{
	int *calls = (int *) user_data;

	(*calls)++;

	return stream->raw_write_function(stream, (uint8_t *) value, strlen(value));
}

/* Fails every value */
static switch_status_t expand_fail_callback(const char *name, const char *value, switch_stream_handle_t *stream, void *user_data)
{
	return SWITCH_STATUS_FALSE;
}

/* Writes the first value unchanged and fails the second */
static switch_status_t expand_fail_second_callback(const char *name, const char *value, switch_stream_handle_t *stream, void *user_data)
{
	int *calls = (int *) user_data;

	if (++(*calls) == 2) {
		return SWITCH_STATUS_FALSE;
	}

	return stream->raw_write_function(stream, (uint8_t *) value, strlen(value));
}

/* Leaves the frame in place so that the core encodes the caller's frame */
static switch_bool_t write_replace_passthrough_callback(switch_media_bug_t *bug, void *user_data, switch_abc_type_t type)
{
	return SWITCH_TRUE;
}

typedef struct {
	switch_mutex_t *mutex;
	int locked;
} mutex_trylock_t;

static void *SWITCH_THREAD_FUNC mutex_trylock_thread(switch_thread_t *thread, void *obj)
{
	mutex_trylock_t *trylock = (mutex_trylock_t *) obj;

	if (switch_mutex_trylock(trylock->mutex) == SWITCH_STATUS_SUCCESS) {
		trylock->locked = 1;
		switch_mutex_unlock(trylock->mutex);
	}

	return NULL;
}

/* Returns 1 when another thread can lock the mutex, so no thread holds it */
static int mutex_is_free(switch_mutex_t *mutex, switch_memory_pool_t *pool)
{
	mutex_trylock_t trylock = { mutex, 0 };
	switch_thread_t *thread = NULL;
	switch_threadattr_t *thd_attr = NULL;
	switch_status_t retval;

	switch_threadattr_create(&thd_attr, pool);
	switch_thread_create(&thread, thd_attr, mutex_trylock_thread, &trylock, pool);
	switch_thread_join(&retval, thread);

	return trylock.locked;
}

FST_CORE_BEGIN("./conf")
{
	FST_SUITE_BEGIN(switch_core_session)
	{
		FST_SETUP_BEGIN()
		{
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
		}
		FST_TEARDOWN_END()

		FST_SESSION_BEGIN(session_external_id)
		{
			switch_core_session_t *session;
			fst_check(switch_core_session_set_external_id(fst_session, switch_core_session_get_uuid(fst_session)) == SWITCH_STATUS_SUCCESS);
			fst_check_string_equals(switch_core_session_get_external_id(fst_session), switch_core_session_get_uuid(fst_session));
			fst_check(switch_core_session_set_external_id(fst_session, "foo") == SWITCH_STATUS_SUCCESS);
			session = switch_core_session_locate("foo");
			fst_requires(session);
			fst_check_string_equals(switch_core_session_get_uuid(session), switch_core_session_get_uuid(fst_session));
			fst_check_string_equals(switch_core_session_get_external_id(session), "foo");
			fst_check(switch_core_session_set_external_id(fst_session, "bar") == SWITCH_STATUS_SUCCESS);
			fst_check_string_equals(switch_core_session_get_external_id(session), "bar");
			fst_requires(switch_core_session_locate("foo") == NULL);
			switch_core_session_rwunlock(session);
			session = switch_core_session_locate("bar");
			fst_requires(session);
			switch_core_session_rwunlock(session);
			session = switch_core_session_locate(switch_core_session_get_uuid(fst_session));
			fst_requires(session);
			switch_core_session_rwunlock(session);
			switch_channel_hangup(fst_channel, SWITCH_CAUSE_NORMAL_CLEARING);
			session = switch_core_session_locate("bar");
			fst_check(session == NULL);
		}
		FST_SESSION_END()

		FST_SESSION_BEGIN(partner_uuid_copy)
		{
			char uuid_str[SWITCH_UUID_FORMATTED_LENGTH + 1] = "";
			char long_bond[SWITCH_UUID_FORMATTED_LENGTH + 10];
			const char *partner_uuid = switch_core_session_get_uuid(fst_session);
			const char *uuid = NULL;
			int pool_moved = 0;

			/* no bond variable: no partner */
			uuid = switch_channel_get_partner_uuid_copy(fst_channel, uuid_str, sizeof(uuid_str));
			fst_check(uuid == NULL);

			/* signal_bond: every lookup copies the uuid into uuid_str, and 1000 lookups take nothing from the session pool */
			switch_channel_set_variable(fst_channel, SWITCH_SIGNAL_BOND_VARIABLE, partner_uuid);
			uuid = partner_uuid_copy_repeat(fst_session, uuid_str, sizeof(uuid_str), 1000, &pool_moved);
			fst_check(uuid == uuid_str);
			fst_check_string_equals(uuid_str, partner_uuid);
			fst_check(!pool_moved);

			/* originate_signal_bond is used when signal_bond is unset, with the same outcome */
			switch_channel_set_variable(fst_channel, SWITCH_SIGNAL_BOND_VARIABLE, NULL);
			switch_channel_set_variable(fst_channel, SWITCH_ORIGINATE_SIGNAL_BOND_VARIABLE, partner_uuid);
			memset(uuid_str, 0, sizeof(uuid_str));
			uuid = partner_uuid_copy_repeat(fst_session, uuid_str, sizeof(uuid_str), 1000, &pool_moved);
			fst_check(uuid == uuid_str);
			fst_check_string_equals(uuid_str, partner_uuid);
			fst_check(!pool_moved);

			/* a signal_bond longer than uuid_str: the copy is cut to SWITCH_UUID_FORMATTED_LENGTH bytes and ends with a NUL */
			memset(long_bond, 'a', sizeof(long_bond) - 1);
			long_bond[sizeof(long_bond) - 1] = '\0';
			switch_channel_set_variable(fst_channel, SWITCH_SIGNAL_BOND_VARIABLE, long_bond);
			memset(uuid_str, 'x', sizeof(uuid_str));
			uuid = switch_channel_get_partner_uuid_copy(fst_channel, uuid_str, sizeof(uuid_str));
			fst_check(uuid == uuid_str);
			fst_check(!memcmp(uuid_str, long_bond, SWITCH_UUID_FORMATTED_LENGTH));
			fst_check(uuid_str[SWITCH_UUID_FORMATTED_LENGTH] == '\0');

			switch_channel_set_variable(fst_channel, SWITCH_SIGNAL_BOND_VARIABLE, NULL);
			switch_channel_set_variable(fst_channel, SWITCH_ORIGINATE_SIGNAL_BOND_VARIABLE, NULL);
		}
		FST_SESSION_END()

		FST_SESSION_BEGIN(expand_variables_callback_values)
		{
			const char *in = "<${cbt_a}|${cbt_b}|${${cbt_n}}|${cbt_a:1}|${cbt_a:-2}|${cbt_arr[1]}|${cbt_unset}>";
			expand_cb_record_t rec = { 0 };
			char *plain = NULL, *out = NULL;

			switch_channel_set_variable(fst_channel, "cbt_a", "abc");
			switch_channel_set_variable_var_check(fst_channel, "cbt_b", "${cbt_a}d", SWITCH_FALSE);
			switch_channel_set_variable(fst_channel, "cbt_n", "cbt_a");
			switch_channel_add_variable_var_check(fst_channel, "cbt_arr", "first", SWITCH_TRUE, SWITCH_STACK_PUSH);
			switch_channel_add_variable_var_check(fst_channel, "cbt_arr", "second", SWITCH_TRUE, SWITCH_STACK_PUSH);

			plain = switch_channel_expand_variables(fst_channel, in);
			fst_check_string_equals(plain, "<abc|abcd|abc|bc|bc|second|>");

			/* each value reaches the callback after nested expansion, offset slicing and indexing; an unset variable arrives as "" */
			out = switch_channel_expand_variables_callback(fst_channel, in, NULL, NULL, expand_bracket_callback, &rec);
			fst_check_string_equals(out, "<[abc]|[abcd]|[abc]|[bc]|[bc]|[second]|[]>");

			/* one call per substituted value: neither the template text nor the nested ${cbt_a} and ${cbt_n} reach it */
			fst_xcheck(rec.calls == 7, "callback called once per substituted value");
			fst_check_string_equals(rec.values[0], "abc");
			fst_check_string_equals(rec.values[1], "abcd");
			fst_check_string_equals(rec.values[2], "abc");
			fst_check_string_equals(rec.values[3], "bc");
			fst_check_string_equals(rec.values[4], "bc");
			fst_check_string_equals(rec.values[5], "second");
			fst_check_string_equals(rec.values[6], "");

			/* the name is the resolved variable name, without :offset or [index] */
			fst_check_string_equals(rec.names[0], "cbt_a");
			fst_check_string_equals(rec.names[1], "cbt_b");
			fst_check_string_equals(rec.names[2], "cbt_a");
			fst_check_string_equals(rec.names[3], "cbt_a");
			fst_check_string_equals(rec.names[4], "cbt_a");
			fst_check_string_equals(rec.names[5], "cbt_arr");
			fst_check_string_equals(rec.names[6], "cbt_unset");

			if (plain != in) {
				switch_safe_free(plain);
			}

			if (out != in) {
				switch_safe_free(out);
			}
		}
		FST_SESSION_END()

		FST_SESSION_BEGIN(expand_variables_callback_unchanged)
		{
			const char *in = "'${cbt_a}',${cbt_unset},\"${cbt_q}\"";
			const char *no_vars = "no variables here";
			char *plain = NULL, *out = NULL;
			int calls = 0;

			switch_channel_set_variable(fst_channel, "cbt_a", "abc");
			switch_channel_set_variable(fst_channel, "cbt_q", "x\"y'z");

			/* a callback returning each value unchanged gives the same result as plain expansion */
			plain = switch_channel_expand_variables(fst_channel, in);
			out = switch_channel_expand_variables_callback(fst_channel, in, NULL, NULL, expand_same_callback, &calls);
			fst_check_string_equals(out, plain);
			fst_xcheck(calls == 3, "callback called for each of the three variables");

			if (plain != in) {
				switch_safe_free(plain);
			}

			if (out != in) {
				switch_safe_free(out);
			}

			/* no variables: the input is returned as is and the callback is not called */
			calls = 0;
			out = switch_channel_expand_variables_callback(fst_channel, no_vars, NULL, NULL, expand_same_callback, &calls);
			fst_xcheck(out == no_vars, "input without variables is returned as is");
			fst_xcheck(calls == 0, "callback not called without variables");
		}
		FST_SESSION_END()

		FST_SESSION_BEGIN(expand_variables_callback_fail)
		{
			char *out = NULL;
			int calls = 0;

			switch_channel_set_variable(fst_channel, "cbt_a", "abc");

			/* a callback failure fails the whole expansion */
			out = switch_channel_expand_variables_callback(fst_channel, "x ${cbt_a} y", NULL, NULL, expand_fail_callback, NULL);
			fst_xcheck(out == NULL, "expansion fails when the callback fails");

			/* a failure after an earlier value was substituted fails the expansion too, and no later value is passed */
			out = switch_channel_expand_variables_callback(fst_channel, "${cbt_a} ${cbt_a:1} ${cbt_a}", NULL, NULL, expand_fail_second_callback, &calls);
			fst_xcheck(out == NULL, "expansion fails when the second callback call fails");
			fst_xcheck(calls == 2, "callback not called after it failed");
		}
		FST_SESSION_END()

		FST_SESSION_BEGIN(expand_variables_callback_api)
		{
			const char *in = "<${strepoch 2020-01-01 00:00:00}>";
			expand_cb_record_t rec = { 0 };
			char *plain = NULL, *out = NULL, *expected = NULL;

			/* an API call reaches the callback once, with the API name and the API output */
			plain = switch_channel_expand_variables(fst_channel, in);
			out = switch_channel_expand_variables_callback(fst_channel, in, NULL, NULL, expand_bracket_callback, &rec);

			fst_xcheck(rec.calls == 1, "callback called once for the API call");
			fst_check_string_equals(rec.names[0], "strepoch");
			fst_xcheck(!zstr(rec.values[0]), "API output passed to the callback");

			expected = switch_mprintf("<%s>", rec.values[0]);
			fst_check_string_equals(plain, expected);
			switch_safe_free(expected);

			expected = switch_mprintf("<[%s]>", rec.values[0]);
			fst_check_string_equals(out, expected);
			switch_safe_free(expected);

			if (plain != in) {
				switch_safe_free(plain);
			}

			if (out != in) {
				switch_safe_free(out);
			}
		}
		FST_SESSION_END()

		FST_SESSION_BEGIN(write_frame_noop_encode_unlocks_frame_codec)
		{
			switch_codec_t *write_codec = switch_core_session_get_write_codec(fst_session);
			switch_codec_t frame_codec = { 0 };
			switch_media_bug_t *bug = NULL;
			switch_frame_t frame = { 0 };
			unsigned char data[SWITCH_RECOMMENDED_BUFFER_SIZE] = { 0 };

			fst_requires(write_codec && write_codec->implementation);
			fst_requires(switch_core_codec_init(&frame_codec, "L16", NULL, NULL, write_codec->implementation->actual_samples_per_second,
											   write_codec->implementation->microseconds_per_packet / 1000, 1,
											   SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);
			fst_requires(switch_core_media_bug_add(fst_session, "test", NULL, write_replace_passthrough_callback, NULL, 0, SMBF_WRITE_REPLACE, &bug) == SWITCH_STATUS_SUCCESS);

			/* an L16 frame with its own codec, at the rate and ptime of the write codec, so the encode is a NOOP */
			frame.codec = &frame_codec;
			frame.data = data;
			frame.buflen = sizeof(data);
			frame.datalen = frame_codec.implementation->decoded_bytes_per_packet;
			frame.samples = frame_codec.implementation->samples_per_packet;
			frame.rate = frame_codec.implementation->actual_samples_per_second;
			frame.channels = 1;

			fst_check(switch_core_session_write_frame(fst_session, &frame, SWITCH_IO_FLAG_NONE, 0) == SWITCH_STATUS_SUCCESS);
			fst_check(frame.codec == write_codec);
			fst_check(mutex_is_free(frame_codec.mutex, fst_pool));
			fst_check(mutex_is_free(write_codec->mutex, fst_pool));

			switch_core_media_bug_remove(fst_session, &bug);
			switch_core_codec_destroy(&frame_codec);
		}
		FST_SESSION_END()
	}
	FST_SUITE_END()
}
FST_CORE_END()
