/*
 * FreeSWITCH Modular Media Switching Software Library / Soft-Switch Application
 * Copyright (C) 2005-2018, Anthony Minessale II <anthm@freeswitch.org>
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
 * Seven Du <dujinfang@gmail.com>
 * Dragos Oancea <dragos@signalwire.com>
 *
 * switch_core_codec.c -- tests codec core functions
 *
 */
#include <switch.h>
#include <stdlib.h>

#include <test/switch_test.h>

static switch_frame_t missing_packet_frame;

/* Stands in for the endpoint's jitter buffer when a packet is missing: it hands on a frame marked SFF_PLC that
   still holds the payload of the last packet it read */
static switch_status_t read_missing_packet_hook(switch_core_session_t *session, switch_frame_t **frame, switch_io_flag_t flags, int stream_id)
{
	missing_packet_frame.flags = SFF_PLC;
	*frame = &missing_packet_frame;

	return SWITCH_STATUS_SUCCESS;
}

FST_CORE_BEGIN("./conf")
{
	FST_SUITE_BEGIN(switch_core_codec)
	{
		FST_SETUP_BEGIN()
		{
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
		}
		FST_TEARDOWN_END()

		FST_SETUP_BEGIN()
		{
			fst_requires_module("mod_opus");
			fst_requires_module("mod_spandsp");
		}
		FST_SETUP_END()

		FST_TEST_BEGIN(test_switch_core_codec_copy)
		{
			switch_codec_t orig_codec = { 0 };
			switch_codec_t new_codec = { 0 };
			switch_status_t status;
			switch_codec_settings_t codec_settings = {{ 0 }};
			status = switch_core_codec_init(&orig_codec,
			"OPUS",
			"mod_opus",
			NULL,
			48000,
			20,
			1, SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE,
			&codec_settings, fst_pool);
			fst_check(status == SWITCH_STATUS_SUCCESS);

			switch_core_codec_copy(&orig_codec, &new_codec, NULL, NULL);
			fst_check(orig_codec.implementation->samples_per_second == new_codec.implementation->samples_per_second);
			fst_check(orig_codec.implementation->actual_samples_per_second == new_codec.implementation->actual_samples_per_second);
			switch_core_codec_destroy(&orig_codec);
			switch_core_codec_destroy(&new_codec);

			status = switch_core_codec_init(&orig_codec,
			"OPUS",
			"mod_opus",
			NULL,
			16000,
			20,
			1, SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE,
			&codec_settings, fst_pool);
			fst_check(status == SWITCH_STATUS_SUCCESS);

			switch_core_codec_copy(&orig_codec, &new_codec, NULL, NULL);
			fst_check(orig_codec.implementation->samples_per_second == new_codec.implementation->samples_per_second);
			fst_check(orig_codec.implementation->actual_samples_per_second == new_codec.implementation->actual_samples_per_second);
			switch_core_codec_destroy(&orig_codec);
			switch_core_codec_destroy(&new_codec);

			status = switch_core_codec_init(&orig_codec,
			"OPUS",
			"mod_opus",
			NULL,
			8000,
			20,
			1, SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE,
			&codec_settings, fst_pool);
			fst_check(status == SWITCH_STATUS_SUCCESS);

			switch_core_codec_copy(&orig_codec, &new_codec, NULL, NULL);
			fst_check(orig_codec.implementation->samples_per_second == new_codec.implementation->samples_per_second);
			fst_check(orig_codec.implementation->actual_samples_per_second == new_codec.implementation->actual_samples_per_second);
			switch_core_codec_destroy(&orig_codec);
			switch_core_codec_destroy(&new_codec);
 
			status = switch_core_codec_init(&orig_codec,
			"G722",
			"mod_spandsp",
			NULL,
			8000,
			20,
			1, SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE,
			&codec_settings, fst_pool);
			fst_check(status == SWITCH_STATUS_SUCCESS);

			switch_core_codec_copy(&orig_codec, &new_codec, NULL, NULL);
			fst_check(orig_codec.implementation->samples_per_second == new_codec.implementation->samples_per_second);
			fst_check(orig_codec.implementation->actual_samples_per_second == new_codec.implementation->actual_samples_per_second);
			switch_core_codec_destroy(&orig_codec);
			switch_core_codec_destroy(&new_codec);

		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_mod_opus_switch_status_false)
		{
			signed char outbuf[SWITCH_RECOMMENDED_BUFFER_SIZE] = { 0 };
			uint32_t decoded_len = 0;
			uint32_t decoded_rate = 48000;
			unsigned int flags = 0;
			switch_codec_t orig_codec = { 0 };
			switch_status_t status;
			switch_codec_settings_t codec_settings = { { 0 } };
			status = switch_core_codec_init(&orig_codec,
											"OPUS",
											"mod_opus",
											NULL,
											48000,
											20,
											1, SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE,
											&codec_settings, fst_pool);
			fst_check(status == SWITCH_STATUS_SUCCESS);

			status = switch_core_codec_decode(&orig_codec, NULL, "test", 5, 48000, outbuf, &decoded_len, &decoded_rate, &flags);
			fst_check_int_equals(status, SWITCH_STATUS_FALSE);
			switch_core_codec_destroy(&orig_codec);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(test_mod_opus_plc_on_new_decoder)
		{
			/* A decoder that has decoded nothing yet is asked to conceal a missing packet, with the buffer the core
			   hands every decode: it makes up one packet, not as much audio as the buffer holds */
			unsigned char missing[1] = { 0 };
			signed char outbuf[SWITCH_RECOMMENDED_BUFFER_SIZE] = { 0 };
			uint32_t decoded_len = sizeof(outbuf);
			uint32_t decoded_rate = 48000;
			unsigned int flags = SFF_PLC;
			switch_codec_t codec = { 0 };
			switch_codec_settings_t codec_settings = { { 0 } };
			switch_status_t status;

			status = switch_core_codec_init(&codec, "OPUS", "mod_opus", NULL, 48000, 20, 1,
											SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, &codec_settings, fst_pool);
			fst_requires(status == SWITCH_STATUS_SUCCESS);

			status = switch_core_codec_decode(&codec, NULL, missing, 0, 48000, outbuf, &decoded_len, &decoded_rate, &flags);
			fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);
			fst_check_int_equals(decoded_len, codec.implementation->decoded_bytes_per_packet);
			fst_check(!(flags & SFF_PLC));

			switch_core_codec_destroy(&codec);
		}
		FST_TEST_END()

		FST_SESSION_BEGIN(test_read_frame_keeps_plc_for_media_bug)
		{
			/* FST_SESSION_BEGIN records the session, so it has a media bug, and with the read codec set to the frame's
			   codec the core decodes the frame only for the bug and returns it as it was read. Whoever decodes it next
			   (the write path of a bridged leg of another codec) has to see that the packet was missing. */
			int16_t pcm[960] = { 0 };
			unsigned char packet[SWITCH_RECOMMENDED_BUFFER_SIZE] = { 0 };
			uint32_t packet_len = sizeof(packet);
			uint32_t rate = 48000;
			unsigned int flags = 0;
			switch_codec_t opus_codec = { 0 };
			switch_codec_settings_t codec_settings = { { 0 } };
			switch_frame_t *read_frame = NULL;
			switch_status_t status;

			status = switch_core_codec_init(&opus_codec, "OPUS", "mod_opus", NULL, 48000, 20, 1,
											SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE, &codec_settings,
											switch_core_session_get_pool(fst_session));
			fst_requires(status == SWITCH_STATUS_SUCCESS);

			status = switch_core_codec_encode(&opus_codec, NULL, pcm, sizeof(pcm), 48000, packet, &packet_len, &rate, &flags);
			fst_requires(status == SWITCH_STATUS_SUCCESS);

			memset(&missing_packet_frame, 0, sizeof(missing_packet_frame));
			missing_packet_frame.codec = &opus_codec;
			missing_packet_frame.data = packet;
			missing_packet_frame.datalen = packet_len;
			missing_packet_frame.buflen = sizeof(packet);
			missing_packet_frame.samples = 960;

			fst_requires(switch_core_session_set_read_codec(fst_session, &opus_codec) == SWITCH_STATUS_SUCCESS);
			switch_core_event_hook_add_read_frame(fst_session, read_missing_packet_hook);

			status = switch_core_session_read_frame(fst_session, &read_frame, SWITCH_IO_FLAG_NONE, 0);

			switch_core_event_hook_remove_read_frame(fst_session, read_missing_packet_hook);
			switch_core_session_set_read_codec(fst_session, NULL);

			fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);
			fst_check(read_frame == &missing_packet_frame);
			fst_check(read_frame && switch_test_flag(read_frame, SFF_PLC));

			switch_core_codec_destroy(&opus_codec);
		}
		FST_SESSION_END()

	}
	FST_SUITE_END()
}
FST_CORE_END()
