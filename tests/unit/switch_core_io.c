/*
 * FreeSWITCH Modular Media Switching Software Library / Soft-Switch Application
 * Copyright (C) 2005-2014, Anthony Minessale II <anthm@freeswitch.org>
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
 *
 * Dragos Oancea <dragos.oancea.3.141592@gmail.com>
 *
 * switch_core_io.c -- tests for switch_core_session_read_frame()
 *
 */

#include <switch.h>
#include <test/switch_test.h>

#define MILLIWATT_PCAP "pcap/milliwatt.pcmu.rtp.pcap"
#define PCMU_PAYLOAD_LEN 160
#define MAX_PCAP_FRAMES 64

typedef struct {
	uint8_t payload[MAX_PCAP_FRAMES][PCMU_PAYLOAD_LEN];
	int count;
} pcap_payloads_t;

typedef struct {
	switch_codec_t codec;
	switch_frame_t frame;
	uint8_t data[SWITCH_RECOMMENDED_BUFFER_SIZE];
	pcap_payloads_t *payloads;
	int next;
	int cng;
} hook_source_t;

typedef struct {
	int init;
	int read;
	int read_replace;
	int read_ping;
	int tap_native_read;
	int close;
	int fail_on_read;
	int16_t replace_value;
	switch_frame_t replace_frame;
	int16_t replace_data[SWITCH_RECOMMENDED_BUFFER_SIZE / 2];
} bug_counts_t;

static hook_source_t hook_source;

static uint32_t rd32(const uint8_t *p, int swap)
{
	uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);

	if (swap) {
		v = ((v & 0xff) << 24) | ((v & 0xff00) << 8) | ((v >> 8) & 0xff00) | (v >> 24);
	}

	return v;
}

static int load_pcmu_pcap(const char *path, pcap_payloads_t *out)
{
	FILE *fp;
	uint8_t ghdr[24], rhdr[16], pkt[2048];
	int swap;

	memset(out, 0, sizeof(*out));

	if (!(fp = fopen(path, "rb")) || fread(ghdr, 1, sizeof(ghdr), fp) != sizeof(ghdr)) {
		if (fp) fclose(fp);
		return -1;
	}

	if (rd32(ghdr, 0) == 0xa1b2c3d4 || rd32(ghdr, 0) == 0xa1b23c4d) {
		swap = 0;
	} else if (rd32(ghdr, 1) == 0xa1b2c3d4 || rd32(ghdr, 1) == 0xa1b23c4d) {
		swap = 1;
	} else {
		fclose(fp);
		return -1;
	}

	while (out->count < MAX_PCAP_FRAMES && fread(rhdr, 1, sizeof(rhdr), fp) == sizeof(rhdr)) {
		uint32_t caplen = rd32(rhdr + 8, swap);
		uint32_t ip_hl, off;

		if (caplen > sizeof(pkt) || fread(pkt, 1, caplen, fp) != caplen) {
			break;
		}

		if (caplen < 14 + 20 + 8 + 12) {
			continue;
		}

		ip_hl = (pkt[14] & 0x0f) * 4;
		off = 14 + ip_hl + 8;

		if (off + 12 + PCMU_PAYLOAD_LEN > caplen || (pkt[off] & 0xc0) != 0x80 || (pkt[off + 1] & 0x7f) != 0) {
			continue;
		}

		memcpy(out->payload[out->count++], pkt + off + 12, PCMU_PAYLOAD_LEN);
	}

	fclose(fp);

	return out->count;
}

static int16_t ulaw_to_linear_ref(uint8_t u)
{
	int t;

	u = ~u;
	t = ((u & 0x0f) << 3) + 0x84;
	t <<= (u & 0x70) >> 4;

	return (int16_t)((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

static switch_status_t pcmu_source_hook(switch_core_session_t *session, switch_frame_t **frame, switch_io_flag_t flags, int stream_id)
{
	hook_source_t *src = &hook_source;

	memset(&src->frame, 0, sizeof(src->frame));
	memcpy(src->data, src->payloads->payload[src->next % src->payloads->count], PCMU_PAYLOAD_LEN);
	src->next++;

	src->frame.codec = &src->codec;
	src->frame.data = src->data;
	src->frame.datalen = PCMU_PAYLOAD_LEN;
	src->frame.buflen = sizeof(src->data);
	src->frame.samples = PCMU_PAYLOAD_LEN;
	src->frame.rate = 8000;
	src->frame.channels = 1;

	if (src->cng) {
		switch_set_flag(&src->frame, SFF_CNG);
	}

	*frame = &src->frame;

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t l16_16k_source_hook(switch_core_session_t *session, switch_frame_t **frame, switch_io_flag_t flags, int stream_id)
{
	hook_source_t *src = &hook_source;
	int16_t *samples = (int16_t *)src->data;
	int i;

	memset(&src->frame, 0, sizeof(src->frame));

	for (i = 0; i < 320; i++) {
		samples[i] = (i % 16 < 8) ? 8000 : -8000;
	}

	src->frame.codec = &src->codec;
	src->frame.data = src->data;
	src->frame.datalen = 640;
	src->frame.buflen = sizeof(src->data);
	src->frame.samples = 320;
	src->frame.rate = 16000;
	src->frame.channels = 1;

	*frame = &src->frame;

	return SWITCH_STATUS_SUCCESS;
}

static switch_bool_t counting_bug_callback(switch_media_bug_t *bug, void *user_data, switch_abc_type_t type)
{
	bug_counts_t *counts = (bug_counts_t *)user_data;

	switch (type) {
	case SWITCH_ABC_TYPE_INIT:
		counts->init++;
		break;
	case SWITCH_ABC_TYPE_READ:
		counts->read++;

		if (counts->fail_on_read) {
			return SWITCH_FALSE;
		}
		break;
	case SWITCH_ABC_TYPE_READ_REPLACE:
		{
			switch_frame_t *rframe = switch_core_media_bug_get_read_replace_frame(bug);
			uint32_t i;

			counts->replace_frame = *rframe;
			counts->replace_frame.data = counts->replace_data;

			for (i = 0; i < rframe->datalen / 2; i++) {
				counts->replace_data[i] = counts->replace_value;
			}

			switch_core_media_bug_set_read_replace_frame(bug, &counts->replace_frame);
			counts->read_replace++;
		}
		break;
	case SWITCH_ABC_TYPE_READ_PING:
		counts->read_ping++;
		break;
	case SWITCH_ABC_TYPE_TAP_NATIVE_READ:
		counts->tap_native_read++;
		break;
	case SWITCH_ABC_TYPE_CLOSE:
		counts->close++;
		break;
	default:
		break;
	}

	return SWITCH_TRUE;
}

static switch_core_session_t *new_null_session(void)
{
	switch_core_session_t *session = NULL;
	switch_call_cause_t cause;

	if (switch_ivr_originate(NULL, &session, &cause, "null/+15553334444", 2, NULL, NULL, NULL, NULL, NULL, SOF_NONE, NULL, NULL) != SWITCH_STATUS_SUCCESS) {
		return NULL;
	}

	return session;
}

static void end_session(switch_core_session_t *session)
{
	if (session) {
		switch_core_media_bug_remove_all(session);
		switch_channel_hangup(switch_core_session_get_channel(session), SWITCH_CAUSE_NORMAL_CLEARING);
		switch_core_session_rwunlock(session);
	}
}

static int read_frames(switch_core_session_t *session, int n, switch_frame_t **last)
{
	switch_frame_t *frame = NULL;
	int i, ok = 0;

	for (i = 0; i < n; i++) {
		if (switch_core_session_read_frame(session, &frame, SWITCH_IO_FLAG_NONE, 0) == SWITCH_STATUS_SUCCESS) {
			ok++;
		}
	}

	if (last) {
		*last = frame;
	}

	return ok;
}

static switch_media_bug_t *add_bug(switch_core_session_t *session, const char *name, bug_counts_t *counts, switch_media_bug_flag_t flags)
{
	switch_media_bug_t *bug = NULL;

	if (switch_core_media_bug_add(session, name, NULL, counting_bug_callback, counts, 0, flags, &bug) != SWITCH_STATUS_SUCCESS) {
		return NULL;
	}

	return bug;
}

FST_CORE_BEGIN("./conf")
{
	FST_SUITE_BEGIN(switch_core_io)
	{
		FST_SETUP_BEGIN()
		{
			fst_requires_module("mod_loopback");
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
		}
		FST_TEARDOWN_END()

		FST_TEST_BEGIN(test_read_frame_native)
		{
			switch_core_session_t *session = new_null_session();
			switch_frame_t *frame = NULL;
			switch_codec_implementation_t read_impl = { 0 };

			fst_requires(session);
			switch_core_session_get_read_impl(session, &read_impl);

			fst_check_int_equals(read_frames(session, 5, &frame), 5);
			fst_requires(frame);
			fst_check(frame->codec != NULL);
			fst_check_int_equals(frame->datalen, read_impl.decoded_bytes_per_packet);
			fst_check(!switch_test_flag(frame, SFF_CNG));

			end_session(session);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_media_bug_passes)
		{
			switch_core_session_t *session = new_null_session();
			bug_counts_t stream = { 0 }, ping = { 0 }, tap = { 0 };

			fst_requires(session);
			fst_requires(add_bug(session, "test_stream", &stream, SMBF_READ_STREAM));
			fst_requires(add_bug(session, "test_ping", &ping, SMBF_READ_PING));
			fst_requires(add_bug(session, "test_tap", &tap, SMBF_TAP_NATIVE_READ));

			fst_check_int_equals(read_frames(session, 10, NULL), 10);

			fst_check_int_equals(stream.init, 1);
			fst_check(stream.read >= 9);
			fst_check(ping.read_ping >= 9);
			fst_check(tap.tap_native_read >= 9);
			fst_check_int_equals(stream.read_ping, 0);
			fst_check_int_equals(ping.read, 0);

			end_session(session);
			fst_check_int_equals(stream.close, 1);
			fst_check_int_equals(ping.close, 1);
			fst_check_int_equals(tap.close, 1);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_read_replace)
		{
			switch_core_session_t *session = new_null_session();
			bug_counts_t replace = { 0 };
			switch_frame_t *frame = NULL;
			int16_t *s;
			uint32_t i, mismatches = 0;

			fst_requires(session);
			replace.replace_value = 1234;
			fst_requires(add_bug(session, "test_replace", &replace, SMBF_READ_REPLACE));

			fst_check_int_equals(read_frames(session, 5, &frame), 5);
			fst_check(replace.read_replace >= 4);
			fst_requires(frame && frame->datalen);

			s = (int16_t *)frame->data;
			for (i = 0; i < frame->datalen / 2; i++) {
				if (s[i] != 1234) {
					mismatches++;
				}
			}
			fst_check_int_equals(mismatches, 0);

			end_session(session);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_bug_pause)
		{
			switch_core_session_t *session = new_null_session();
			bug_counts_t stream = { 0 };
			switch_media_bug_t *bug;
			int before;

			fst_requires(session);
			fst_requires((bug = add_bug(session, "test_pause", &stream, SMBF_READ_STREAM)));

			read_frames(session, 3, NULL);
			fst_check(stream.read > 0);

			switch_core_media_bug_set_flag(bug, SMBF_PAUSE);
			before = stream.read;
			read_frames(session, 5, NULL);
			fst_check_int_equals(stream.read, before);

			switch_core_media_bug_clear_flag(bug, SMBF_PAUSE);
			read_frames(session, 3, NULL);
			fst_check(stream.read > before);

			end_session(session);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_bug_pruned_when_callback_fails)
		{
			switch_core_session_t *session = new_null_session();
			bug_counts_t stream = { 0 };

			fst_requires(session);
			stream.fail_on_read = 1;
			fst_requires(add_bug(session, "test_prune", &stream, SMBF_READ_STREAM));
			fst_check_int_equals(switch_core_media_bug_count(session, "test_prune"), 1);

			read_frames(session, 5, NULL);

			fst_check_int_equals(stream.read, 1);
			fst_check_int_equals(stream.close, 1);
			fst_check_int_equals(switch_core_media_bug_count(session, "test_prune"), 0);

			end_session(session);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_transcode_pcmu_pcap)
		{
			switch_core_session_t *session = new_null_session();
			pcap_payloads_t *payloads = NULL;
			switch_frame_t *frame = NULL;
			int i, frames_checked = 0;
			uint32_t mismatches = 0;

			fst_requires(session);

			payloads = switch_core_session_alloc(session, sizeof(*payloads));
			fst_requires(load_pcmu_pcap(MILLIWATT_PCAP, payloads) >= 10);

			memset(&hook_source, 0, sizeof(hook_source));
			hook_source.payloads = payloads;
			fst_requires(switch_core_codec_init(&hook_source.codec, "PCMU", NULL, NULL, 8000, 20, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL,
												switch_core_session_get_pool(session)) == SWITCH_STATUS_SUCCESS);
			switch_core_event_hook_add_read_frame(session, pcmu_source_hook);

			for (i = 0; i < 10; i++) {
				int16_t *pcm;
				const uint8_t *ulaw = payloads->payload[i];
				int j;

				fst_requires(switch_core_session_read_frame(session, &frame, SWITCH_IO_FLAG_NONE, 0) == SWITCH_STATUS_SUCCESS);
				fst_requires(frame && frame->codec);
				fst_check_int_equals(frame->datalen, PCMU_PAYLOAD_LEN * 2);
				fst_check(frame->codec->implementation->ianacode != 0);

				pcm = (int16_t *)frame->data;
				for (j = 0; j < PCMU_PAYLOAD_LEN; j++) {
					if (pcm[j] != ulaw_to_linear_ref(ulaw[j])) {
						mismatches++;
					}
				}
				frames_checked++;
			}

			fst_check_int_equals(frames_checked, 10);
			fst_check_int_equals(mismatches, 0);

			switch_core_event_hook_remove_read_frame(session, pcmu_source_hook);
			switch_core_codec_destroy(&hook_source.codec);
			end_session(session);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_cng_not_decoded)
		{
			switch_core_session_t *session = new_null_session();
			pcap_payloads_t *payloads = NULL;
			switch_frame_t *frame = NULL;

			fst_requires(session);

			payloads = switch_core_session_alloc(session, sizeof(*payloads));
			fst_requires(load_pcmu_pcap(MILLIWATT_PCAP, payloads) > 0);

			memset(&hook_source, 0, sizeof(hook_source));
			hook_source.payloads = payloads;
			hook_source.cng = 1;
			fst_requires(switch_core_codec_init(&hook_source.codec, "PCMU", NULL, NULL, 8000, 20, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL,
												switch_core_session_get_pool(session)) == SWITCH_STATUS_SUCCESS);
			switch_core_event_hook_add_read_frame(session, pcmu_source_hook);

			fst_requires(switch_core_session_read_frame(session, &frame, SWITCH_IO_FLAG_NONE, 0) == SWITCH_STATUS_SUCCESS);
			fst_requires(frame);
			fst_check(switch_test_flag(frame, SFF_CNG));
			fst_check(frame == &hook_source.frame);

			switch_core_event_hook_remove_read_frame(session, pcmu_source_hook);
			switch_core_codec_destroy(&hook_source.codec);
			end_session(session);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_read_frame_resample_16k)
		{
			switch_core_session_t *session = new_null_session();
			switch_frame_t *frame = NULL;
			switch_codec_implementation_t read_impl = { 0 };
			int i, ok = 0;
			int64_t energy = 0;

			fst_requires(session);
			switch_core_session_get_read_impl(session, &read_impl);
			fst_requires(read_impl.actual_samples_per_second == 8000);

			memset(&hook_source, 0, sizeof(hook_source));
			fst_requires(switch_core_codec_init(&hook_source.codec, "L16", NULL, NULL, 16000, 20, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL,
												switch_core_session_get_pool(session)) == SWITCH_STATUS_SUCCESS);
			switch_core_event_hook_add_read_frame(session, l16_16k_source_hook);

			for (i = 0; i < 5; i++) {
				if (switch_core_session_read_frame(session, &frame, SWITCH_IO_FLAG_NONE, 0) == SWITCH_STATUS_SUCCESS && frame) {
					ok++;
				}
			}

			fst_check_int_equals(ok, 5);
			fst_requires(frame && frame->data);
			fst_check_int_equals(frame->datalen, read_impl.decoded_bytes_per_packet);

			for (i = 0; i < (int)(frame->datalen / 2); i++) {
				int16_t v = ((int16_t *)frame->data)[i];
				energy += v < 0 ? -v : v;
			}
			fst_check(energy > 0);

			switch_core_event_hook_remove_read_frame(session, l16_16k_source_hook);
			switch_core_codec_destroy(&hook_source.codec);
			end_session(session);
		}
		FST_TEST_END()
	}
	FST_SUITE_END()
}
FST_CORE_END()
