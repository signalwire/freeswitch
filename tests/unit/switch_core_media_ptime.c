/*
 * FreeSWITCH Modular Media Switching Software Library / Soft-Switch Application
 * Copyright (C) 2005-2026, Anthony Minessale II <anthm@freeswitch.org>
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
 * switch_core_media_ptime.c -- tests for per-leg ptime: implementation lookup,
 * byte level repacketizer and the SCC_AUDIO_REPACKETIZE codec control
 */

#include <switch.h>
#include <test/switch_test.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

static const switch_codec_implementation_t *get_imp(const char *pref)
{
	const switch_codec_implementation_t *codecs[1] = { 0 };
	char fmtp[SWITCH_MAX_CODECS][MAX_FMTP_LEN];
	char *prefs[1];

	prefs[0] = (char *) pref;

	if (switch_loadable_module_get_codecs_sorted(codecs, fmtp, 1, prefs, 1) != 1) {
		return NULL;
	}

	return codecs[0];
}

static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t start)
{
	uint32_t i;

	for (i = 0; i < len; i++) {
		buf[i] = (uint8_t) ((start + i) * 7 + 3);
	}
}

static int opus_frame_samples(const uint8_t *pkt)
{
	static const int silk[4] = { 480, 960, 1920, 2880 };
	static const int hybrid[2] = { 480, 960 };
	static const int celt[4] = { 120, 240, 480, 960 };
	int config = pkt[0] >> 3;

	if (config < 12) return silk[config & 3];
	if (config < 16) return hybrid[config & 1];
	return celt[config & 3];
}

static int opus_frame_count(const uint8_t *pkt, uint32_t len)
{
	int code = pkt[0] & 3;

	if (code == 0) return 1;
	if (code == 1 || code == 2) return 2;
	return len > 1 ? (pkt[1] & 0x3f) : 0;
}

static switch_status_t opus_encode_tone(switch_codec_t *codec, uint32_t seq, uint8_t *out, uint32_t *out_len)
{
	int16_t pcm[SWITCH_RECOMMENDED_BUFFER_SIZE / 2];
	uint32_t samples = codec->implementation->decoded_bytes_per_packet / 2;
	uint32_t rate = codec->implementation->actual_samples_per_second;
	uint32_t enc_rate = 0;
	unsigned int flag = 0;
	uint32_t i;

	for (i = 0; i < samples; i++) {
		double t = (double) (seq * samples + i) / rate;
		pcm[i] = (int16_t) (8000.0 * sin(2.0 * M_PI * 440.0 * t));
	}

	*out_len = SWITCH_RECOMMENDED_BUFFER_SIZE;

	return switch_core_codec_encode(codec, NULL, pcm, samples * 2, rate, out, out_len, &enc_rate, &flag);
}

static switch_status_t opus_repack(switch_codec_t *codec, const uint8_t *in, uint32_t in_len, uint32_t out_usec,
								   uint8_t *out, switch_codec_repacketize_t *r)
{
	memset(r, 0, sizeof(*r));
	r->in = in;
	r->in_len = in_len;
	r->out_usec = out_usec;
	r->out = out;
	r->out_buflen = SWITCH_RECOMMENDED_BUFFER_SIZE;

	return switch_core_codec_control(codec, SCC_AUDIO_REPACKETIZE, SCCT_NONE, r, SCCT_NONE, NULL, NULL, NULL);
}

static int open_udp_listener(switch_port_t *port)
{
	struct sockaddr_in addr = { 0 };
	socklen_t alen = sizeof(addr);
	struct timeval tv = { 2, 0 };
	int fd;

	if ((fd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
		return -1;
	}

	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = inet_addr("127.0.0.1");
	addr.sin_port = 0;

	if (bind(fd, (struct sockaddr *) &addr, sizeof(addr)) < 0 || getsockname(fd, (struct sockaddr *) &addr, &alen) < 0) {
		close(fd);
		return -1;
	}

	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	*port = ntohs(addr.sin_port);

	return fd;
}

FST_CORE_BEGIN("./conf_ptime")
{
	FST_SUITE_BEGIN(switch_core_media_ptime)
	{
		FST_SETUP_BEGIN()
		{
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
		}
		FST_TEARDOWN_END()

		FST_TEST_BEGIN(test_find_ptime_impl)
		{
			const switch_codec_implementation_t *pcmu20 = get_imp("PCMU@20i");
			const switch_codec_implementation_t *found;

			fst_requires(pcmu20 != NULL);

			found = switch_core_media_find_ptime_impl(pcmu20, 40, 0);
			fst_requires(found != NULL);
			fst_check_int_equals(found->microseconds_per_packet, 40000);
			fst_check_int_equals(found->encoded_bytes_per_packet, 320);
			fst_check_string_equals(found->iananame, "PCMU");

			fst_check(switch_core_media_find_ptime_impl(pcmu20, 20, 0) == pcmu20);
			fst_check(switch_core_media_find_ptime_impl(pcmu20, 40, 30) == NULL);
			fst_check(switch_core_media_find_ptime_impl(pcmu20, 30, 30) != NULL);
			fst_check(switch_core_media_find_ptime_impl(pcmu20, 7, 0) == NULL);
			fst_check(switch_core_media_find_ptime_impl(pcmu20, 0, 0) == NULL);
			fst_check(switch_core_media_find_ptime_impl(NULL, 20, 0) == NULL);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_find_ptime_impl_g729)
		{
			const switch_codec_implementation_t *g729_20, *found;

			fst_requires_module("mod_g729");
			fst_requires((g729_20 = get_imp("G729@20i")) != NULL);

			found = switch_core_media_find_ptime_impl(g729_20, 30, 0);
			fst_requires(found != NULL);
			fst_check_int_equals(found->encoded_bytes_per_packet, 30);
			fst_check_int_equals(found->bits_per_second, g729_20->bits_per_second);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repack_unit_size)
		{
			const switch_codec_implementation_t *pcmu20 = get_imp("PCMU@20i");
			const switch_codec_implementation_t *pcmu30 = get_imp("PCMU@30i");
			const switch_codec_implementation_t *pcmu40 = get_imp("PCMU@40i");
			const switch_codec_implementation_t *pcma40 = get_imp("PCMA@40i");

			fst_requires(pcmu20 && pcmu30 && pcmu40 && pcma40);

			fst_check_int_equals(switch_core_media_repack_unit_size(pcmu20, pcmu40), 8);
			fst_check_int_equals(switch_core_media_repack_unit_size(pcmu40, pcmu20), 8);
			fst_check_int_equals(switch_core_media_repack_unit_size(pcmu20, pcmu30), 8);
			fst_check_int_equals(switch_core_media_repack_unit_size(pcmu20, pcmu20), 0);
			fst_check_int_equals(switch_core_media_repack_unit_size(pcmu20, pcma40), 0);
			fst_check_int_equals(switch_core_media_repack_unit_size(NULL, pcmu40), 0);
			fst_check_int_equals(switch_core_media_repack_unit_size(pcmu20, NULL), 0);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repack_unit_size_frame_codecs)
		{
			const switch_codec_implementation_t *g729_20, *g729_30, *g729_40;
			const switch_codec_implementation_t *gsm20, *gsm40, *opus20, *opus40;

			fst_requires_module("mod_g729");
			g729_20 = get_imp("G729@20i");
			g729_30 = get_imp("G729@30i");
			g729_40 = get_imp("G729@40i");
			fst_requires(g729_20 && g729_30 && g729_40);

			fst_check_int_equals(switch_core_media_repack_unit_size(g729_20, g729_40), 10);
			fst_check_int_equals(switch_core_media_repack_unit_size(g729_20, g729_30), 10);
			fst_check_int_equals(switch_core_media_repack_unit_size(g729_40, g729_20), 10);

			if ((gsm20 = get_imp("GSM@20i")) && (gsm40 = get_imp("GSM@40i"))) {
				fst_check_int_equals(switch_core_media_repack_unit_size(gsm20, gsm40), 33);
			}

			if ((opus20 = get_imp("opus@48000h@20i")) && (opus40 = get_imp("opus@48000h@40i"))) {
				fst_check_int_equals(switch_core_media_repack_unit_size(opus20, opus40), 0);
			}
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repacker_join)
		{
			const switch_codec_implementation_t *pcmu20 = get_imp("PCMU@20i");
			const switch_codec_implementation_t *pcmu40 = get_imp("PCMU@40i");
			switch_media_repacker_t *rp = NULL;
			uint8_t in[160], expect[320], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t len;
			int i;

			fst_requires(pcmu20 && pcmu40);
			fst_requires(switch_media_repacker_create(&rp, pcmu20, pcmu40) == SWITCH_STATUS_SUCCESS);
			fst_check(switch_media_repacker_matches(rp, pcmu20, pcmu40));
			fst_check(!switch_media_repacker_matches(rp, pcmu40, pcmu20));
			fst_check_int_equals(switch_media_repacker_unit_size(rp), 8);

			for (i = 0; i < 6; i++) {
				fill_pattern(in, sizeof(in), i * 160);
				fst_check(switch_media_repacker_feed(rp, in, sizeof(in)) == SWITCH_STATUS_SUCCESS);

				len = sizeof(out);

				if (i % 2 == 0) {
					fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_NOTFOUND);
					fst_check_int_equals(len, 0);
				} else {
					fill_pattern(expect, sizeof(expect), (i - 1) * 160);
					fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_SUCCESS);
					fst_check_int_equals(len, 320);
					fst_check(!memcmp(out, expect, 320));
					len = sizeof(out);
					fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_NOTFOUND);
				}
			}

			switch_media_repacker_destroy(&rp);
			fst_check(rp == NULL);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repacker_split)
		{
			const switch_codec_implementation_t *pcmu20 = get_imp("PCMU@20i");
			const switch_codec_implementation_t *pcmu40 = get_imp("PCMU@40i");
			switch_media_repacker_t *rp = NULL;
			uint8_t in[320], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t len;

			fst_requires(pcmu20 && pcmu40);
			fst_requires(switch_media_repacker_create(&rp, pcmu40, pcmu20) == SWITCH_STATUS_SUCCESS);

			fill_pattern(in, sizeof(in), 0);
			fst_check(switch_media_repacker_feed(rp, in, sizeof(in)) == SWITCH_STATUS_SUCCESS);

			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(len, 160);
			fst_check(!memcmp(out, in, 160));

			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(len, 160);
			fst_check(!memcmp(out, in + 160, 160));

			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_NOTFOUND);

			switch_media_repacker_destroy(&rp);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repacker_non_integer_ratio)
		{
			const switch_codec_implementation_t *pcmu20 = get_imp("PCMU@20i");
			const switch_codec_implementation_t *pcmu30 = get_imp("PCMU@30i");
			switch_media_repacker_t *rp = NULL;
			uint8_t in[160], stream[480], got[480], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t len, total = 0;
			int i, packets = 0;

			fst_requires(pcmu20 && pcmu30);
			fst_requires(switch_media_repacker_create(&rp, pcmu20, pcmu30) == SWITCH_STATUS_SUCCESS);

			fill_pattern(stream, sizeof(stream), 0);

			for (i = 0; i < 3; i++) {
				memcpy(in, stream + i * 160, 160);
				fst_check(switch_media_repacker_feed(rp, in, sizeof(in)) == SWITCH_STATUS_SUCCESS);

				for (;;) {
					len = sizeof(out);
					if (switch_media_repacker_read(rp, out, &len) != SWITCH_STATUS_SUCCESS) break;
					fst_check_int_equals(len, 240);
					memcpy(got + total, out, len);
					total += len;
					packets++;
				}
			}

			fst_check_int_equals(packets, 2);
			fst_check_int_equals(total, 480);
			fst_check(!memcmp(got, stream, 480));

			switch_media_repacker_destroy(&rp);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repacker_errors)
		{
			const switch_codec_implementation_t *pcmu20 = get_imp("PCMU@20i");
			const switch_codec_implementation_t *pcmu40 = get_imp("PCMU@40i");
			const switch_codec_implementation_t *pcma40 = get_imp("PCMA@40i");
			switch_media_repacker_t *rp = NULL;
			uint8_t in[320], small[100];
			uint32_t len;

			fst_requires(pcmu20 && pcmu40 && pcma40);

			fst_check(switch_media_repacker_create(&rp, pcmu20, pcma40) == SWITCH_STATUS_NOTIMPL);
			fst_check(rp == NULL);
			fst_check(switch_media_repacker_create(&rp, pcmu20, pcmu20) == SWITCH_STATUS_NOTIMPL);

			fst_requires(switch_media_repacker_create(&rp, pcmu40, pcmu20) == SWITCH_STATUS_SUCCESS);

			fill_pattern(in, sizeof(in), 0);
			fst_check(switch_media_repacker_feed(rp, in, 161) == SWITCH_STATUS_IGNORE);
			fst_check(switch_media_repacker_feed(rp, NULL, 160) == SWITCH_STATUS_FALSE);
			fst_check(switch_media_repacker_feed(rp, in, 0) == SWITCH_STATUS_FALSE);

			fst_check(switch_media_repacker_feed(rp, in, sizeof(in)) == SWITCH_STATUS_SUCCESS);
			len = sizeof(small);
			fst_check(switch_media_repacker_read(rp, small, &len) == SWITCH_STATUS_MEMERR);

			switch_media_repacker_reset(rp);
			len = sizeof(in);
			fst_check(switch_media_repacker_read(rp, in, &len) == SWITCH_STATUS_NOTFOUND);

			switch_media_repacker_destroy(&rp);
			switch_media_repacker_destroy(&rp);
			switch_media_repacker_destroy(NULL);
			switch_media_repacker_reset(NULL);
			fst_check(switch_media_repacker_feed(NULL, in, 160) == SWITCH_STATUS_FALSE);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_repacker_g729_sid)
		{
			const switch_codec_implementation_t *g729_20, *g729_40;
			switch_media_repacker_t *rp = NULL;
			uint8_t in[22], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t len;

			fst_requires_module("mod_g729");
			g729_20 = get_imp("G729@20i");
			g729_40 = get_imp("G729@40i");
			fst_requires(g729_20 && g729_40);
			fst_requires(switch_media_repacker_create(&rp, g729_20, g729_40) == SWITCH_STATUS_SUCCESS);

			fill_pattern(in, 20, 0);
			fst_check(switch_media_repacker_feed(rp, in, 20) == SWITCH_STATUS_SUCCESS);
			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_NOTFOUND);

			fill_pattern(in, 22, 20);
			fst_check(switch_media_repacker_feed(rp, in, 22) == SWITCH_STATUS_SUCCESS);
			fst_check(switch_media_repacker_feed(rp, in, 20) == SWITCH_STATUS_INUSE);

			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(len, 40);

			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(len, 2);
			fst_check(!memcmp(out, in + 20, 2));

			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_NOTFOUND);

			fill_pattern(in, 12, 100);
			fst_check(switch_media_repacker_feed(rp, in, 12) == SWITCH_STATUS_SUCCESS);
			len = sizeof(out);
			fst_check(switch_media_repacker_read(rp, out, &len) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(len, 12);
			fst_check(!memcmp(out, in, 12));

			switch_media_repacker_destroy(&rp);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_codec_control_not_supported)
		{
			switch_codec_t codec = { 0 };
			switch_codec_repacketize_t r;
			uint8_t in[160] = { 0 }, out[SWITCH_RECOMMENDED_BUFFER_SIZE];

			fst_requires(switch_core_codec_init(&codec, "PCMU", NULL, NULL, 8000, 40, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);

			fst_check(opus_repack(&codec, in, sizeof(in), 40000, out, &r) != SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(r.handled, 0);
			fst_check_int_equals(r.out_len, 0);

			switch_core_codec_destroy(&codec);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_opus_repacketize_join)
		{
			switch_codec_t enc20 = { 0 }, out40 = { 0 };
			switch_codec_repacketize_t r;
			uint8_t pkt[4][SWITCH_RECOMMENDED_BUFFER_SIZE], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t pkt_len[4];
			int i;

			fst_requires_module("mod_opus");
			fst_requires(switch_core_codec_init(&enc20, "opus", NULL, NULL, 48000, 20, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);
			fst_requires(switch_core_codec_init(&out40, "opus", NULL, NULL, 48000, 40, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);

			for (i = 0; i < 4; i++) {
				fst_requires(opus_encode_tone(&enc20, i, pkt[i], &pkt_len[i]) == SWITCH_STATUS_SUCCESS);
				fst_requires(pkt_len[i] > 0);
				fst_check_int_equals(opus_frame_samples(pkt[i]), 960);
			}

			for (i = 0; i < 4; i++) {
				fst_check(opus_repack(&out40, pkt[i], pkt_len[i], 40000, out, &r) == SWITCH_STATUS_SUCCESS);
				fst_check_int_equals(r.handled, 1);
				fst_check_int_equals(r.more, 0);

				if (i % 2 == 0) {
					fst_check_int_equals(r.out_len, 0);
				} else {
					fst_check(r.out_len >= pkt_len[i - 1] + pkt_len[i] - 1);
					fst_check(r.out_len <= pkt_len[i - 1] + pkt_len[i] + 2);
					fst_check_int_equals(out[0] >> 2, pkt[i][0] >> 2);
					fst_check_int_equals(opus_frame_count(out, r.out_len), 2);
					fst_check_int_equals(opus_frame_samples(out), 960);
				}
			}

			switch_core_codec_destroy(&enc20);
			switch_core_codec_destroy(&out40);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_opus_repacketize_split)
		{
			switch_codec_t enc40 = { 0 }, out20 = { 0 };
			switch_codec_repacketize_t r;
			uint8_t pkt[SWITCH_RECOMMENDED_BUFFER_SIZE], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t pkt_len, first_len;
			switch_status_t status;

			fst_requires_module("mod_opus");
			fst_requires(switch_core_codec_init(&enc40, "opus", NULL, NULL, 48000, 40, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);
			fst_requires(switch_core_codec_init(&out20, "opus", NULL, NULL, 48000, 20, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);

			fst_requires(opus_encode_tone(&enc40, 0, pkt, &pkt_len) == SWITCH_STATUS_SUCCESS);

			status = opus_repack(&out20, pkt, pkt_len, 20000, out, &r);
			fst_check_int_equals(r.handled, 1);

			if (opus_frame_samples(pkt) == 960) {
				fst_check_int_equals(opus_frame_count(pkt, pkt_len), 2);
				fst_check(status == SWITCH_STATUS_SUCCESS);
				fst_check(r.out_len > 0);
				fst_check_int_equals(r.more, 1);
				fst_check_int_equals(opus_frame_count(out, r.out_len), 1);
				fst_check_int_equals(out[0] >> 2, pkt[0] >> 2);
				first_len = r.out_len;

				memset(&r, 0, sizeof(r));
				r.out_usec = 20000;
				r.out = out;
				r.out_buflen = sizeof(out);
				fst_check(switch_core_codec_control(&out20, SCC_AUDIO_REPACKETIZE, SCCT_NONE, &r, SCCT_NONE, NULL, NULL, NULL) == SWITCH_STATUS_SUCCESS);
				fst_check(r.out_len > 0);
				fst_check_int_equals(r.more, 0);
				fst_check_int_equals(opus_frame_count(out, r.out_len), 1);
				fst_check(first_len + r.out_len <= pkt_len);

				memset(&r, 0, sizeof(r));
				r.out_usec = 20000;
				r.out = out;
				r.out_buflen = sizeof(out);
				fst_check(switch_core_codec_control(&out20, SCC_AUDIO_REPACKETIZE, SCCT_NONE, &r, SCCT_NONE, NULL, NULL, NULL) == SWITCH_STATUS_SUCCESS);
				fst_check_int_equals(r.out_len, 0);
			} else {
				fst_check(status != SWITCH_STATUS_SUCCESS);
				fst_check_int_equals(r.out_len, 0);
			}

			switch_core_codec_destroy(&enc40);
			switch_core_codec_destroy(&out20);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_opus_repacketize_fallback_and_reset)
		{
			switch_codec_t enc20 = { 0 }, enc10 = { 0 }, out40 = { 0 };
			switch_codec_repacketize_t r;
			uint8_t p20[SWITCH_RECOMMENDED_BUFFER_SIZE], p10[SWITCH_RECOMMENDED_BUFFER_SIZE], out[SWITCH_RECOMMENDED_BUFFER_SIZE];
			uint32_t l20, l10;

			fst_requires_module("mod_opus");
			fst_requires(switch_core_codec_init(&enc20, "opus", NULL, NULL, 48000, 20, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);
			fst_requires(switch_core_codec_init(&enc10, "opus", NULL, NULL, 48000, 10, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);
			fst_requires(switch_core_codec_init(&out40, "opus", NULL, NULL, 48000, 40, 1,
												SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, NULL, fst_pool) == SWITCH_STATUS_SUCCESS);

			fst_requires(opus_encode_tone(&enc20, 0, p20, &l20) == SWITCH_STATUS_SUCCESS);
			fst_requires(opus_encode_tone(&enc10, 0, p10, &l10) == SWITCH_STATUS_SUCCESS);
			fst_requires(opus_frame_samples(p10) == 480);

			fst_check(opus_repack(&out40, p20, l20, 40000, out, &r) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(r.out_len, 0);

			fst_check(opus_repack(&out40, p10, l10, 40000, out, &r) != SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(r.handled, 1);
			fst_check_int_equals(r.out_len, 0);

			fst_check(opus_repack(&out40, p20, l20, 40000, out, &r) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(r.out_len, 0);
			fst_check(opus_repack(&out40, p20, l20, 40000, out, &r) == SWITCH_STATUS_SUCCESS);
			fst_check(r.out_len > 0);
			fst_check_int_equals(opus_frame_count(out, r.out_len), 2);

			fst_check(opus_repack(&out40, p20, l20, 40000, out, &r) == SWITCH_STATUS_SUCCESS);
			memset(&r, 0, sizeof(r));
			r.reset = 1;
			fst_check(switch_core_codec_control(&out40, SCC_AUDIO_REPACKETIZE, SCCT_NONE, &r, SCCT_NONE, NULL, NULL, NULL) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(r.handled, 1);
			fst_check(opus_repack(&out40, p20, l20, 40000, out, &r) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(r.out_len, 0);

			fst_check(opus_repack(&out40, p20, l20, 30000, out, &r) != SWITCH_STATUS_SUCCESS);

			switch_core_codec_destroy(&enc20);
			switch_core_codec_destroy(&enc10);
			switch_core_codec_destroy(&out40);
		}
		FST_TEST_END()
		FST_TEST_BEGIN(test_rtp_write_interval_api)
		{
			switch_rtp_t *rtp = NULL;
			switch_rtp_flag_t flags[SWITCH_RTP_FLAG_INVALID] = { 0 };
			const char *err = NULL;
			switch_port_t peer_port = 0;
			int fd;

			fst_requires((fd = open_udp_listener(&peer_port)) >= 0);
			flags[SWITCH_RTP_FLAG_USE_TIMER] = 1;

			rtp = switch_rtp_new("127.0.0.1", switch_rtp_request_port("127.0.0.1"), "127.0.0.1", peer_port, 0, 160, 20 * 1000, flags, "soft", &err, fst_pool, 0, 0);
			fst_requires(rtp != NULL);

			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(rtp), 160);
			fst_check_int_equals(switch_rtp_get_write_ms_per_packet(rtp), 20000);

			fst_check(switch_rtp_set_write_interval(rtp, 40000, 320) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(rtp), 320);
			fst_check_int_equals(switch_rtp_get_write_ms_per_packet(rtp), 40000);
			fst_check_int_equals(switch_rtp_get_default_samples_per_interval(rtp), 160);

			fst_check(switch_rtp_set_write_interval(rtp, 40000, 0) == SWITCH_STATUS_FALSE);
			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(rtp), 320);

			fst_check(switch_rtp_set_write_interval(rtp, 20000, 160) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(rtp), 160);

			fst_check(switch_rtp_set_write_interval(rtp, 40000, 320) == SWITCH_STATUS_SUCCESS);
			fst_check(switch_rtp_change_interval(rtp, 30000, 240) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(switch_rtp_get_default_samples_per_interval(rtp), 240);
			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(rtp), 320);

			fst_check(switch_rtp_set_write_interval(rtp, 0, 0) == SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(rtp), 240);
			fst_check_int_equals(switch_rtp_get_write_ms_per_packet(rtp), 30000);

			fst_check(switch_rtp_set_write_interval(NULL, 40000, 320) == SWITCH_STATUS_FALSE);
			fst_check_int_equals(switch_rtp_get_write_samples_per_interval(NULL), 0);

			switch_rtp_destroy(&rtp);
			close(fd);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_rtp_asymmetric_write_timestamps)
		{
			switch_rtp_t *rtp = NULL;
			switch_rtp_flag_t flags[SWITCH_RTP_FLAG_INVALID] = { 0 };
			const char *err = NULL;
			switch_port_t peer_port = 0;
			uint8_t payload[320], pkt[1500];
			uint32_t ts[4] = { 0 };
			switch_time_t when[4] = { 0 };
			int fd, i, got = 0;

			fst_requires((fd = open_udp_listener(&peer_port)) >= 0);
			flags[SWITCH_RTP_FLAG_USE_TIMER] = 1;

			rtp = switch_rtp_new("127.0.0.1", switch_rtp_request_port("127.0.0.1"), "127.0.0.1", peer_port, 0, 160, 20 * 1000, flags, "soft", &err, fst_pool, 0, 0);
			fst_requires(rtp != NULL);
			fst_requires(switch_rtp_set_write_interval(rtp, 40000, 320) == SWITCH_STATUS_SUCCESS);

			fill_pattern(payload, sizeof(payload), 0);

			for (i = 0; i < 4; i++) {
				switch_frame_t frame = { 0 };
				ssize_t n;

				frame.data = payload;
				frame.datalen = sizeof(payload);
				frame.buflen = sizeof(payload);
				frame.samples = 320;

				fst_check(switch_rtp_write_frame(rtp, &frame) > 0);

				if ((n = recv(fd, pkt, sizeof(pkt), 0)) == 12 + (ssize_t) sizeof(payload)) {
					ts[got] = ntohl(*(uint32_t *) (pkt + 4));
					when[got] = switch_time_now();
					fst_check(!memcmp(pkt + 12, payload, sizeof(payload)));
					got++;
				}
			}

			fst_check_int_equals(got, 4);

			for (i = 1; i < got; i++) {
				fst_check_int_equals(ts[i] - ts[i - 1], 320);
				fst_check_int_range((int) ((when[i] - when[i - 1]) / 1000), 40, 15);
			}

			switch_rtp_destroy(&rtp);
			close(fd);
		}
		FST_TEST_END()
		FST_TEST_BEGIN(test_frame_buffer_pop_timeout)
		{
			switch_frame_buffer_t *fb = NULL;
			switch_frame_t frame = { 0 }, *dup = NULL;
			uint8_t data[20] = { 1, 2, 3 };
			void *pop = NULL;
			switch_time_t start;

			fst_requires(switch_frame_buffer_create(&fb, 10) == SWITCH_STATUS_SUCCESS);

			start = switch_time_now();
			fst_check(switch_frame_buffer_pop_timeout(fb, &pop, 20000) != SWITCH_STATUS_SUCCESS);
			fst_check((switch_time_now() - start) >= 15000);
			fst_check(pop == NULL);

			frame.data = data;
			frame.datalen = sizeof(data);
			frame.buflen = sizeof(data);
			frame.timestamp = 1234;
			fst_requires(switch_frame_buffer_dup(fb, &frame, &dup) == SWITCH_STATUS_SUCCESS);
			fst_requires(switch_frame_buffer_push(fb, dup) == SWITCH_STATUS_SUCCESS);

			fst_check(switch_frame_buffer_pop_timeout(fb, &pop, 20000) == SWITCH_STATUS_SUCCESS);
			fst_requires(pop != NULL);
			dup = (switch_frame_t *) pop;
			fst_check_int_equals(dup->datalen, sizeof(data));
			fst_check_int_equals(dup->timestamp, 1234);
			fst_check(!memcmp(dup->data, data, sizeof(data)));
			switch_frame_buffer_free(fb, &dup);

			switch_frame_buffer_destroy(&fb);
		}
		FST_TEST_END()
	}
	FST_SUITE_END()
}
FST_CORE_END()
