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
 * switch_jitterbuffer.c -- tests for the RTP jitter buffer
 *
 */

#include <switch.h>
#include <switch_jitterbuffer.h>
#include <test/switch_test.h>

#define PAYLOAD_LEN 160
#define PACKET_LEN (SWITCH_RTP_HEADER_LEN + PAYLOAD_LEN)

static void make_packet(switch_rtp_packet_t *p, uint16_t seq, uint32_t ts)
{
	memset(p, 0, sizeof(*p));
	p->header.version = 2;
	p->header.pt = 0;
	p->header.seq = htons(seq);
	p->header.ts = htonl(ts);
	p->header.ssrc = htonl(0x12345678);
	memset(p->body, (int)(seq & 0xff), PAYLOAD_LEN);
}

static void put(switch_jb_t *jb, uint16_t seq, uint32_t ts)
{
	switch_rtp_packet_t p;

	make_packet(&p, seq, ts);
	switch_jb_put_packet(jb, &p, PACKET_LEN);
}

static int get(switch_jb_t *jb, uint16_t *seq, uint32_t *ts)
{
	switch_rtp_packet_t p;
	switch_size_t len = sizeof(p);
	switch_status_t status;

	memset(&p, 0, sizeof(p));
	status = switch_jb_get_packet(jb, &p, &len);

	if (seq) *seq = ntohs(p.header.seq);
	if (ts) *ts = ntohl(p.header.ts);

	return status == SWITCH_STATUS_SUCCESS;
}

FST_MINCORE_BEGIN("./conf")
{
	FST_SUITE_BEGIN(switch_jitterbuffer)
	{
		FST_SETUP_BEGIN()
		{
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
		}
		FST_TEARDOWN_END()

		FST_TEST_BEGIN(test_audio_reorders_by_seq)
		{
			switch_jb_t *jb = NULL;
			uint16_t order[] = { 1002, 1000, 1004, 1001, 1003, 1005, 1006 };
			uint16_t seq = 0;
			int i, got = 0, in_order = 1;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 2, 10, NULL) == SWITCH_STATUS_SUCCESS);

			for (i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++) {
				put(jb, order[i], 8000 + (order[i] - 1000) * 160);
			}

			for (i = 0; i < 5; i++) {
				if (get(jb, &seq, NULL)) {
					if (seq != 1000 + got) in_order = 0;
					got++;
				}
			}

			fst_check_int_equals(got, 5);
			fst_check(in_order);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_audio_seq_wrap_mid_stream)
		{
			switch_jb_t *jb = NULL;
			uint16_t seq = 0, expect = 65530;
			int i, got = 0, in_order = 1;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);

			put(jb, 65530, 0);
			put(jb, 65531, 160);
			fst_requires(get(jb, &seq, NULL));
			fst_check_int_equals(seq, 65530);
			expect = 65531;
			got = 1;

			for (i = 0; i < 8; i++) {
				put(jb, (uint16_t)(65532 + i), 320 + i * 160);
			}

			for (i = 0; i < 9; i++) {
				if (get(jb, &seq, NULL)) {
					if (seq != expect) in_order = 0;
					expect++;
					got++;
				}
			}

			fst_check(got >= 8);
			fst_check(in_order);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_audio_start_straddling_seq_wrap)
		{
			switch_jb_t *jb = NULL;
			uint16_t seq = 0;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);

			put(jb, 0, 320);
			put(jb, 1, 480);
			put(jb, 65534, 0);
			put(jb, 65535, 160);

			fst_requires(get(jb, &seq, NULL));
			fst_check_int_equals(seq, 65534);
			fst_requires(get(jb, &seq, NULL));
			fst_check_int_equals(seq, 65535);
			fst_requires(get(jb, &seq, NULL));
			fst_check_int_equals(seq, 0);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_ts_mode_start_straddling_ts_wrap)
		{
			switch_jb_t *jb = NULL;
			uint32_t ts = 0;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);
			switch_jb_ts_mode(jb, 160, 8000);

			put(jb, 3, 0);
			put(jb, 4, 160);
			put(jb, 1, 0xFFFFFEC0);
			put(jb, 2, 0xFFFFFF60);

			fst_requires(get(jb, NULL, &ts));
			fst_check(ts == 0xFFFFFEC0);
			fst_requires(get(jb, NULL, &ts));
			fst_check(ts == 0xFFFFFF60);
			fst_requires(get(jb, NULL, &ts));
			fst_check(ts == 0);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_audio_missing_packet_reports_plc)
		{
			switch_jb_t *jb = NULL;
			uint16_t seq = 0;
			switch_rtp_packet_t p;
			switch_size_t len = sizeof(p);
			switch_status_t status;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);

			put(jb, 2000, 0);
			put(jb, 2002, 320);
			put(jb, 2003, 480);

			fst_requires(get(jb, &seq, NULL));
			fst_check_int_equals(seq, 2000);

			status = switch_jb_get_packet(jb, &p, &len);
			fst_check(status == SWITCH_STATUS_NOTFOUND);
			fst_check_int_equals(ntohs(p.header.seq), 2001);

			fst_requires(get(jb, &seq, NULL));
			fst_check_int_equals(seq, 2002);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_audio_long_stream_through_seq_wrap)
		{
			switch_jb_t *jb = NULL;
			uint16_t start = 60000, seq = 0, prev = 0;
			uint32_t n, total = 70000, got = 0, out_of_order = 0;
			int have_prev = 0;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 3, 20, NULL) == SWITCH_STATUS_SUCCESS);

			for (n = 0; n < total; n += 4) {
				uint32_t k;
				uint32_t order[4] = { 1, 0, 3, 2 };

				for (k = 0; k < 4; k++) {
					uint32_t i = n + order[k];
					put(jb, (uint16_t)(start + i), (uint32_t)(i * 160));
				}

				for (k = 0; k < 4; k++) {
					if (get(jb, &seq, NULL)) {
						if (have_prev && seq != (uint16_t)(prev + 1)) {
							out_of_order++;
						}
						prev = seq;
						have_prev = 1;
						got++;
					}
				}
			}

			fst_check_int_equals(out_of_order, 0);
			fst_check(got > total - 10);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_video_nack_before_first_read)
		{
			switch_jb_t *jb = NULL;
			uint32_t nack;

			fst_requires(switch_jb_create(&jb, SJB_VIDEO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);

			put(jb, 100, 9000);
			put(jb, 101, 9000);
			put(jb, 103, 12000);

			nack = switch_jb_pop_nack(jb);
			fst_check_int_equals(ntohs((uint16_t)(nack & 0xffff)), 102);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_video_nack_across_seq_wrap)
		{
			switch_jb_t *jb = NULL;
			uint32_t nack;
			uint16_t blp;

			fst_requires(switch_jb_create(&jb, SJB_VIDEO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);

			put(jb, 65532, 9000);
			put(jb, 65533, 9000);
			put(jb, 1, 12000);

			nack = switch_jb_pop_nack(jb);
			blp = ntohs((uint16_t)(nack >> 16));

			fst_check_int_equals(ntohs((uint16_t)(nack & 0xffff)), 65534);
			fst_check_int_equals(blp, 0x3);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_get_frames_reports_highest)
		{
			switch_jb_t *jb = NULL;
			uint32_t min = 0, max = 0, cur = 0, highest = 12345;

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 2, 10, NULL) == SWITCH_STATUS_SUCCESS);

			switch_jb_get_frames(jb, &min, &max, &cur, &highest);

			fst_check_int_equals(min, 2);
			fst_check_int_equals(max, 10);
			fst_check_int_equals(cur, 2);
			fst_check_int_equals(highest, 2);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_peek_frame_exact_buffer)
		{
			switch_jb_t *jb = NULL;
			switch_frame_t frame = { 0 };
			uint8_t buf[PAYLOAD_LEN];

			fst_requires(switch_jb_create(&jb, SJB_AUDIO, 1, 10, NULL) == SWITCH_STATUS_SUCCESS);

			put(jb, 500, 0);
			put(jb, 501, 160);

			memset(buf, 0, sizeof(buf));
			frame.data = buf;
			frame.buflen = sizeof(buf);

			fst_requires(switch_jb_peek_frame(jb, 0, 500, 1, &frame) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(frame.seq, 501);
			fst_check_int_equals(frame.datalen, PAYLOAD_LEN);
			fst_check_int_equals(buf[0], 501 & 0xff);
			fst_check_int_equals(buf[PAYLOAD_LEN - 1], 501 & 0xff);

			switch_jb_destroy(&jb);
		}
		FST_TEST_END()
	}
	FST_SUITE_END()
}
FST_CORE_END()
