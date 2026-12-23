/*
 * FreeSWITCH Modular Media Switching Software Library / Soft-Switch Application
 * Copyright (C) 2005-2021, Anthony Minessale II <anthm@freeswitch.org>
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
 * switch_core_media.c -- tests for the core media layer.
 */

#include <switch.h>
#include <test/switch_test.h>

/* Negotiate a one-line SRTP audio offer carrying a=crypto:<crypto> on a fresh null/ session that prefers
   <suites> (colon-separated, in order), and return a strdup of the suite that check_incoming_crypto()
   picked (rtp_secure_media_negotiated), or NULL if none was. The caller frees the result. */
static char *negotiate_crypto_offer(const char *suites, const char *crypto)
{
	switch_core_session_t *session = NULL;
	switch_channel_t *channel;
	switch_call_cause_t cause;
	switch_media_handle_t *media_handle;
	switch_core_media_params_t *mparams;
	uint8_t p = 0;
	const char *negotiated;
	char *r_sdp, *result = NULL;

	switch_ivr_originate(NULL, &session, &cause, "null/+15553334444", 2, NULL, NULL, NULL, NULL, NULL, SOF_NONE, NULL, NULL);
	if (!session) {
		return NULL;
	}
	channel = switch_core_session_get_channel(session);

	mparams = switch_core_session_alloc(session, sizeof(switch_core_media_params_t));
	mparams->num_codecs = 1;
	mparams->inbound_codec_string = switch_core_session_strdup(session, "PCMU");
	mparams->outbound_codec_string = switch_core_session_strdup(session, "PCMU");
	mparams->rtpip = switch_core_session_strdup(session, "127.0.0.1");

	if (switch_media_handle_create(&media_handle, session, mparams) == SWITCH_STATUS_SUCCESS) {
		/* a null/ originate is outbound, so the plain rtp_secure_media variable applies */
		switch_channel_set_variable(channel, "rtp_secure_media", "optional");
		switch_channel_set_variable(channel, "rtp_secure_media_suites", suites);
		switch_channel_set_variable(channel, "absolute_codec_string", "PCMU");

		r_sdp = switch_core_session_sprintf(session,
			"v=0\n"
			"o=- 1 1 IN IP4 127.0.0.1\n"
			"s=-\n"
			"c=IN IP4 127.0.0.1\n"
			"t=0 0\n"
			"m=audio 11114 RTP/SAVP 0\n"
			"a=rtpmap:0 PCMU/8000\n"
			"a=crypto:%s\n", crypto);

		switch_core_media_prepare_codecs(session, SWITCH_FALSE);
		/* The suite is chosen before the key is parsed, so the overall match result is not what's under test */
		switch_core_media_negotiate_sdp(session, r_sdp, &p, SDP_OFFER);

		if ((negotiated = switch_channel_get_variable(channel, "rtp_secure_media_negotiated"))) {
			result = strdup(negotiated);
		}
	}

	switch_channel_hangup(channel, SWITCH_CAUSE_NORMAL_CLEARING);
	switch_core_session_rwunlock(session);

	return result;
}

/* Generate a local SDP offer on a fresh null/ session that prefers <suites>, and return a strdup of it, or
   NULL if none was generated. The caller frees the result. */
static char *gen_crypto_offer(const char *suites)
{
	switch_core_session_t *session = NULL;
	switch_channel_t *channel;
	switch_call_cause_t cause;
	switch_media_handle_t *media_handle;
	switch_core_media_params_t *mparams;
	char *result = NULL;

	switch_ivr_originate(NULL, &session, &cause, "null/+15553334444", 2, NULL, NULL, NULL, NULL, NULL, SOF_NONE, NULL, NULL);
	if (!session) {
		return NULL;
	}
	channel = switch_core_session_get_channel(session);

	/* num_codecs is left at 0 here: prepare_codecs() only loads the codec list when it's empty, and
	   generating an offer needs it */
	mparams = switch_core_session_alloc(session, sizeof(switch_core_media_params_t));
	mparams->inbound_codec_string = switch_core_session_strdup(session, "PCMU");
	mparams->outbound_codec_string = switch_core_session_strdup(session, "PCMU");
	mparams->rtpip = switch_core_session_strdup(session, "127.0.0.1");

	if (switch_media_handle_create(&media_handle, session, mparams) == SWITCH_STATUS_SUCCESS) {
		switch_channel_set_variable(channel, "rtp_secure_media", "optional");
		switch_channel_set_variable(channel, "rtp_secure_media_suites", suites);
		switch_channel_set_variable(channel, "absolute_codec_string", "PCMU");

		switch_core_media_prepare_codecs(session, SWITCH_FALSE);
		switch_core_media_gen_local_sdp(session, SDP_OFFER, "127.0.0.1", 11116, NULL, 1);

		if (mparams->local_sdp_str) {
			result = strdup(mparams->local_sdp_str);
		}
	}

	switch_channel_hangup(channel, SWITCH_CAUSE_NORMAL_CLEARING);
	switch_core_session_rwunlock(session);

	return result;
}

FST_CORE_BEGIN("./conf")
{
	FST_SUITE_BEGIN(switch_core_media)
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

		FST_TEST_BEGIN(test_add_crypto_keysalt_bounds)
		{
			switch_core_session_t *session = NULL;
			switch_status_t status;
			switch_call_cause_t cause;
			switch_secure_settings_t ssec;
			int i;

			/* Writable buffers: switch_core_media_add_crypto() strips spaces in place. Each key||salt is a
			   40-char base64 that decodes to the 30-byte key+salt of AES_CM_128_HMAC_SHA1_80. RFC 4568 crypto
			   line: "<tag> <suite> inline:<key||salt> ["|" lifetime] ["|" MKI ":" length]". rfc_full and
			   rfc_mki_only are the RFC's two verbatim examples; a multi-key attribute requires every key to
			   carry an equal-length MKI (RFC 4568 section 6.1). '/' (base64 63) decodes to 0xFF bytes. */
			char valid_crypto[]     = "1 AES_CM_128_HMAC_SHA1_80 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
			char nonzero_crypto[]   = "1 AES_CM_128_HMAC_SHA1_80 inline:////////////////////////////////////////";
			char rfc_full[]         = "1 AES_CM_128_HMAC_SHA1_80 inline:d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj|2^20|1:4";
			char rfc_mki_only[]     = "1 AES_CM_128_HMAC_SHA1_80 inline:YUJDZGVmZ2hpSktMbW9QUXJzVHVWd3l6MTIzNDU2|1066:4";
			char rfc_multikey[]     = "1 AES_CM_128_HMAC_SHA1_80 inline:d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj|2^20|1:4 inline:YUJDZGVmZ2hpSktMbW9QUXJzVHVWd3l6MTIzNDU2|2^20|2:4";
			char zero_len_space[]   = "1 AES_CM_128_HMAC_SHA1_80 inline: AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
			char zero_len_pipe[]    = "1 AES_CM_128_HMAC_SHA1_80 inline:|2^20|1:4";
			char short_keysalt[]    = "1 AES_CM_128_HMAC_SHA1_80 inline:QUJD";
			char overlong_keysalt[] = "1 AES_CM_128_HMAC_SHA1_80 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
			char zero_len_tail[]    = "1 AES_CM_128_HMAC_SHA1_80 inline: AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
			/* Other suites carry longer key+salts (RFC 6188): AES_192 is 38 bytes (52 base64 chars),
			   AES_256 is 46 bytes (64 chars - the largest keysalt that fits the copy buffer). Both
			   decode to all-0xFF bytes. aes256_short is a 128-length keysalt (30 bytes) offered under
			   the 256 suite. */
			char aes192_crypto[]    = "1 AES_192_CM_HMAC_SHA1_80 inline://////////////////////////////////////////////////8=";
			char aes256_crypto[]    = "1 AES_256_CM_HMAC_SHA1_80 inline://///////////////////////////////////////////////////////////w==";
			char aes256_short[]     = "1 AES_256_CM_HMAC_SHA1_80 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";

			/* Independent base64 reference decode (not the parser's) of RFC 4568's first example key||salt. */
			unsigned char rfc_full_raw[30] = {
				0x77, 0x44, 0x66, 0x76, 0x67, 0x26, 0x54, 0x2b, 0x29, 0x78,
				0x47, 0x37, 0x40, 0x66, 0x62, 0x35, 0x6a, 0x55, 0x2c, 0x52,
				0x61, 0x41, 0x7d, 0x5c, 0x7c, 0x70, 0x30, 0x25, 0x2a, 0x23 };
			unsigned char ff_raw[46];	/* all-'/' keysalts decode to 0xFF bytes; raw_len of them compared per suite */

			/* One row per crypto line: expected add_crypto() result and, for accepted lines, the expected
			   decoded key+salt over raw_len bytes (raw == NULL skips the content check). Covers: valid AES-128;
			   byte-exact decode; RFC lifetime+MKI, MKI-only (lifetime/MKI disambiguation) and multi-key
			   (loop + buffer reuse); the AES-192 (38-byte) and AES-256 (46-byte, max-length) suite key+salts;
			   a keysalt too short for its suite; both zero-length rejects (space and '|' opts branch); short
			   decode; over-long. */
			struct {
				const char *desc;
				char *crypto;
				switch_status_t expect;
				const unsigned char *raw;
				size_t raw_len;
			} cases[] = {
				{ "well-formed keysalt (AES-128)", valid_crypto,     SWITCH_STATUS_SUCCESS, NULL,         0  },
				{ "byte-exact decode (AES-128)",   nonzero_crypto,   SWITCH_STATUS_SUCCESS, ff_raw,       30 },
				{ "RFC lifetime+MKI key",          rfc_full,         SWITCH_STATUS_SUCCESS, rfc_full_raw, 30 },
				{ "RFC MKI-only key",              rfc_mki_only,     SWITCH_STATUS_SUCCESS, NULL,         0  },
				{ "RFC multi-key attribute",       rfc_multikey,     SWITCH_STATUS_SUCCESS, rfc_full_raw, 30 },
				{ "AES-192 keysalt (38-byte)",     aes192_crypto,    SWITCH_STATUS_SUCCESS, ff_raw,       38 },
				{ "AES-256 keysalt (46-byte)",     aes256_crypto,    SWITCH_STATUS_SUCCESS, ff_raw,       46 },
				{ "keysalt too short for AES-256", aes256_short,     SWITCH_STATUS_FALSE,   NULL,         0  },
				{ "zero-length keysalt (space)",   zero_len_space,   SWITCH_STATUS_FALSE,   NULL,         0  },
				{ "zero-length keysalt (pipe)",    zero_len_pipe,    SWITCH_STATUS_FALSE,   NULL,         0  },
				{ "short keysalt",                 short_keysalt,    SWITCH_STATUS_FALSE,   NULL,         0  },
				{ "over-long keysalt",             overlong_keysalt, SWITCH_STATUS_FALSE,   NULL,         0  },
				{ "zero-length, long tail",        zero_len_tail,    SWITCH_STATUS_FALSE,   NULL,         0  },
			};

			memset(ff_raw, 0xFF, sizeof(ff_raw));

			status = switch_ivr_originate(NULL, &session, &cause, "null/+15553334444", 2, NULL, NULL, NULL, NULL, NULL, SOF_NONE, NULL, NULL);
			if (!session) {
				fst_fail("failed to originate session");
				goto add_crypto_bounds_done;
			}
			fst_xcheck(status == SWITCH_STATUS_SUCCESS, "originate must succeed");

			for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
				memset(&ssec, 0, sizeof(ssec));
				ssec.remote_crypto_key = cases[i].crypto;

				status = switch_core_media_add_crypto(session, &ssec, SWITCH_RTP_CRYPTO_RECV);
				fst_xcheck(status == cases[i].expect,
					switch_core_sprintf(fst_pool, "add_crypto(%s): unexpected status", cases[i].desc));

				if (cases[i].raw) {
					fst_xcheck(memcmp(ssec.remote_raw_key, cases[i].raw, cases[i].raw_len) == 0,
						switch_core_sprintf(fst_pool, "add_crypto(%s): decoded key+salt mismatch", cases[i].desc));
				}
			}

		add_crypto_bounds_done:
			if (session) {
				switch_channel_hangup(switch_core_session_get_channel(session), SWITCH_CAUSE_NORMAL_CLEARING);
				switch_core_session_rwunlock(session);
			}
		}
		FST_TEST_END()

		FST_TEST_BEGIN(crypto_str2type_exact_names)
		{
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_256_GCM"), AEAD_AES_256_GCM);
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_256_GCM_8"), AEAD_AES_256_GCM_8);
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_128_GCM"), AEAD_AES_128_GCM);
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_128_GCM_8"), AEAD_AES_128_GCM_8);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(crypto_str2type_does_not_confuse_prefix_suites)
		{
			/* Regression test: "AEAD_AES_256_GCM" is a string-prefix of "AEAD_AES_256_GCM_8".
			   A GCM_8 suite name must never be misidentified as the shorter GCM suite
			   (or vice versa), no matter what order the two appear in SUITES[]. */
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_256_GCM_8"), AEAD_AES_256_GCM_8);
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_128_GCM_8"), AEAD_AES_128_GCM_8);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(crypto_str2type_with_trailing_key_material)
		{
			/* real callers pass the suite name followed by key material, eg the tail
			   of an SDP "a=crypto:" line, not an isolated token */
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_256_GCM_8 inline:AbCdEf=="), AEAD_AES_256_GCM_8);
			fst_check_int_equals(switch_core_media_crypto_str2type("AEAD_AES_256_GCM inline:AbCdEf=="), AEAD_AES_256_GCM);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(crypto_str2type_invalid)
		{
			fst_check_int_equals(switch_core_media_crypto_str2type("BOGUS_SUITE"), CRYPTO_INVALID);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(incoming_crypto_does_not_confuse_prefix_suites)
		{
			/* Regression test: with the shorter "AEAD_AES_256_GCM" preferred ahead of "AEAD_AES_256_GCM_8",
			   a substring search of the a=crypto line finds the shorter name inside a GCM_8 offer and
			   negotiates the wrong suite. Key is 44 zero bytes, the AEAD_AES_256 key+salt length. */
			char *negotiated = negotiate_crypto_offer("AEAD_AES_256_GCM:AEAD_AES_256_GCM_8",
				"1 AEAD_AES_256_GCM_8 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");

			fst_check_string_equals(negotiated, "AEAD_AES_256_GCM_8");
			switch_safe_free(negotiated);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(incoming_crypto_does_not_confuse_prefix_suites_reversed)
		{
			/* The opposite preference order: a plain GCM offer must not be claimed by GCM_8 */
			char *negotiated = negotiate_crypto_offer("AEAD_AES_256_GCM_8:AEAD_AES_256_GCM",
				"1 AEAD_AES_256_GCM inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");

			fst_check_string_equals(negotiated, "AEAD_AES_256_GCM");
			switch_safe_free(negotiated);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(incoming_crypto_alias)
		{
			/* An offer using a suite's alias (here the AES_CM_256 spelling of AES_256_CM_HMAC_SHA1_80)
			   negotiates under that alias. Key is 46 zero bytes, the AES_256 key+salt length. */
			char *negotiated = negotiate_crypto_offer("AES_256_CM_HMAC_SHA1_80",
				"1 AES_CM_256_HMAC_SHA1_80 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==");

			fst_check_string_equals(negotiated, "AES_CM_256_HMAC_SHA1_80");
			switch_safe_free(negotiated);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(incoming_crypto_case_insensitive)
		{
			/* RFC 4568 suite names are ABNF quoted strings, which are case-insensitive. A lowercase offer
			   still negotiates, and the canonical name is what gets recorded. */
			char *negotiated = negotiate_crypto_offer("AEAD_AES_256_GCM:AEAD_AES_256_GCM_8",
				"1 aead_aes_256_gcm_8 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");

			fst_check_string_equals(negotiated, "AEAD_AES_256_GCM_8");
			switch_safe_free(negotiated);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(suite_prefs_accept_alias)
		{
			/* GH #1251: the alias spelling in rtp_secure_media_suites used to be rejected as an invalid
			   suite, leaving nothing to negotiate. Key is 46 zero bytes, the AES_256 key+salt length. */
			char *negotiated = negotiate_crypto_offer("AES_CM_256_HMAC_SHA1_80",
				"1 AES_CM_256_HMAC_SHA1_80 inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==");

			fst_check_string_equals(negotiated, "AES_CM_256_HMAC_SHA1_80");
			switch_safe_free(negotiated);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(suite_prefs_comma_separated)
		{
			/* GH #920: the documented comma-separated form, with or without spaces. The offered suite is
			   second in the list, so it's only reachable if the comma splits. Key is 28 zero bytes, the
			   AEAD_AES_128 key+salt length. */
			char *negotiated = negotiate_crypto_offer("AEAD_AES_256_GCM_8,AEAD_AES_128_GCM",
				"1 AEAD_AES_128_GCM inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==");

			fst_check_string_equals(negotiated, "AEAD_AES_128_GCM");
			switch_safe_free(negotiated);

			negotiated = negotiate_crypto_offer("AEAD_AES_256_GCM_8, AEAD_AES_128_GCM",
				"1 AEAD_AES_128_GCM inline:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==");

			fst_check_string_equals(negotiated, "AEAD_AES_128_GCM");
			switch_safe_free(negotiated);
		}
		FST_TEST_END()

		FST_TEST_BEGIN(outgoing_offer_gcm_8)
		{
			/* GH #1251: with AEAD_AES_256_GCM_8 in rtp_secure_media_suites, the offer must carry an a=crypto
			   line for it. Alone it always did; in a comma-separated list the whole value used to be rejected,
			   leaving no a=crypto lines at all. */
			char *sdp = gen_crypto_offer("AEAD_AES_256_GCM_8");

			fst_check_string_has(sdp, " AEAD_AES_256_GCM_8 inline:");
			fst_check_string_does_not_have(sdp, " AEAD_AES_256_GCM inline:");
			switch_safe_free(sdp);

			sdp = gen_crypto_offer("AEAD_AES_256_GCM_8, AEAD_AES_128_GCM");

			fst_check_string_has(sdp, " AEAD_AES_256_GCM_8 inline:");
			fst_check_string_has(sdp, " AEAD_AES_128_GCM inline:");
			switch_safe_free(sdp);
		}
		FST_TEST_END()
	}
	FST_SUITE_END()
}
FST_CORE_END()
