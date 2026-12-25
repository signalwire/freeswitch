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
 * Contributor(s):
 * Dan Ryan <dan@acceleratenetworks.com>
 *
 * test_udptl.c -- Unit tests for the UDPTL packet builder and parser in udptl.c
 *
 */

#include <switch.h>
#include <test/switch_test.h>
#include "../udptl.c"

/* Run test
   make test/test_udptl && libtool --mode=execute valgrind --leak-check=full --log-file=vg.log ./test/test_udptl && cat vg.log */

#define TEST_PACKETS	200
/* Room after the LOCAL_FAX_MAX_DATAGRAM octets a packet may use, so an entry written past
   the end lands in the guard, and is reported, instead of smashing the stack */
#define GUARD_OCTETS	(2*LOCAL_FAX_MAX_DATAGRAM)
#define GUARD_FILL		0x5A

static uint8_t tx_msg[TEST_PACKETS][LOCAL_FAX_MAX_DATAGRAM];
static int tx_len[TEST_PACKETS];

typedef struct {
	int got[TEST_PACKETS];
	int delivered;
	int corrupt;
	int bad_seq;
} rx_log_t;

typedef struct {
	int built;
	int failed;
	int overrun;
	int oversize;
	int rejected;
	int dropped;
} link_result_t;

static int rx_handler(void *user_data, const uint8_t msg[], int len, int seq_no)
{
	rx_log_t *log = (rx_log_t *) user_data;
	int i;

	if (seq_no < 0 || seq_no >= TEST_PACKETS) {
		log->bad_seq++;
		return 0;
	}
	/* An FEC entry is as long as the longest packet it covers, so a packet rebuilt from
	   one may carry trailing zero octets. Anything else is a wrongly rebuilt packet. */
	if (len < tx_len[seq_no] || memcmp(msg, tx_msg[seq_no], tx_len[seq_no]) != 0) {
		log->corrupt++;
		return 0;
	}
	for (i = tx_len[seq_no]; i < len; i++) {
		if (msg[i] != 0) {
			log->corrupt++;
			return 0;
		}
	}
	if (!log->got[seq_no]) {
		log->got[seq_no] = 1;
		log->delivered++;
	}
	return 0;
}

/* IFP packets of varying length between min_len and max_len (the first is max_len), with
   contents which differ from packet to packet, so a wrongly rebuilt packet never matches */
static void make_packets(int min_len, int max_len)
{
	int seq;
	int i;

	for (seq = 0; seq < TEST_PACKETS; seq++) {
		tx_len[seq] = max_len - (seq*37) % (max_len - min_len + 1);
		for (i = 0; i < tx_len[seq]; i++) {
			tx_msg[seq][i] = (uint8_t) (seq*31 + i*7 + 1);
		}
	}
}

/* The smallest packet which can carry a primary packet of msg_len octets */
static int smallest_packet(int scheme, int msg_len)
{
	return 2 + ((msg_len < 0x80) ? 1 : 2) + msg_len + ((scheme == UDPTL_ERROR_CORRECTION_FEC) ? 4 : 2);
}

/* Build a packet for every IFP packet, the way mod_spandsp does, into a buffer of
   LOCAL_FAX_MAX_DATAGRAM octets followed by guard octets, and pass the packets to a
   receiver, leaving out every drop_every'th packet. */
static void run_link(int scheme, int span, int entries, int far_max, int drop_every, rx_log_t *log, link_result_t *res)
{
	udptl_state_t tx;
	udptl_state_t rx;
	uint8_t buf[LOCAL_FAX_MAX_DATAGRAM + GUARD_OCTETS];
	int seq;
	int len;
	int i;

	memset(log, 0, sizeof(*log));
	memset(res, 0, sizeof(*res));
	udptl_init(&tx, scheme, span, entries, rx_handler, NULL);
	udptl_init(&rx, scheme, span, entries, rx_handler, log);
	udptl_set_far_max_datagram(&tx, far_max);

	for (seq = 0; seq < TEST_PACKETS; seq++) {
		memset(buf, GUARD_FILL, sizeof(buf));
		len = udptl_build_packet(&tx, buf, tx_msg[seq], tx_len[seq]);
		for (i = LOCAL_FAX_MAX_DATAGRAM; i < (int) sizeof(buf); i++) {
			if (buf[i] != GUARD_FILL) {
				res->overrun++;
				break;
			}
		}
		if (len <= 0) {
			res->failed++;
			continue;
		}
		res->built++;
		if (len > far_max && len > smallest_packet(scheme, tx_len[seq])) {
			res->oversize++;
		}
		/* Never drop the last packet, as nothing follows to recover it */
		if (drop_every && (seq % drop_every) == drop_every - 1 && seq < TEST_PACKETS - 1) {
			res->dropped++;
			continue;
		}
		if (udptl_rx_packet(&rx, buf, len) < 0) {
			res->rejected++;
		}
	}
}

FST_BEGIN()
{

FST_SUITE_BEGIN(udptl)
{

FST_SETUP_BEGIN()
{
}
FST_SETUP_END()

FST_TEARDOWN_BEGIN()
{
}
FST_TEARDOWN_END()

/* Redundancy entries for large IFP packets (e.g. V.34 rate image data) must never be
   written beyond the caller's LOCAL_FAX_MAX_DATAGRAM octet buffer */
FST_TEST_BEGIN(redundancy_large_packets_stay_in_buffer)
{
	rx_log_t log;
	link_result_t res;

	make_packets(150, 394);
	run_link(UDPTL_ERROR_CORRECTION_REDUNDANCY, 0, 3, LOCAL_FAX_MAX_DATAGRAM, 0, &log, &res);

	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.failed, 0);
	fst_check_int_equals(res.oversize, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.bad_seq, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);
}
FST_TEST_END()

/* The same for FEC entries */
FST_TEST_BEGIN(fec_large_packets_stay_in_buffer)
{
	rx_log_t log;
	link_result_t res;

	make_packets(150, 392);
	run_link(UDPTL_ERROR_CORRECTION_FEC, 3, 3, LOCAL_FAX_MAX_DATAGRAM, 0, &log, &res);

	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.failed, 0);
	fst_check_int_equals(res.oversize, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.bad_seq, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);
}
FST_TEST_END()

/* A smaller far end maximum datagram size limits the entries, but never the primary packet */
FST_TEST_BEGIN(small_far_max_datagram)
{
	rx_log_t log;
	link_result_t res;

	make_packets(20, 250);
	run_link(UDPTL_ERROR_CORRECTION_REDUNDANCY, 0, 3, 160, 0, &log, &res);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.failed, 0);
	fst_check_int_equals(res.oversize, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);

	run_link(UDPTL_ERROR_CORRECTION_FEC, 2, 3, 160, 0, &log, &res);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.failed, 0);
	fst_check_int_equals(res.oversize, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);
}
FST_TEST_END()

/* Primary packets too long to send with a sequence number and an error recovery field
   are refused, not truncated */
FST_TEST_BEGIN(oversize_primary_refused)
{
	udptl_state_t s;
	uint8_t msg[LOCAL_FAX_MAX_DATAGRAM + 1] = { 0 };
	uint8_t buf[LOCAL_FAX_MAX_DATAGRAM + GUARD_OCTETS];
	int i;
	int overrun;

	udptl_init(&s, UDPTL_ERROR_CORRECTION_REDUNDANCY, 0, 3, rx_handler, NULL);
	memset(buf, GUARD_FILL, sizeof(buf));
	fst_check(udptl_build_packet(&s, buf, msg, 0) < 0);
	fst_check(udptl_build_packet(&s, buf, msg, LOCAL_FAX_MAX_DATAGRAM + 1) < 0);
	fst_check(udptl_build_packet(&s, buf, msg, LOCAL_FAX_MAX_DATAGRAM) < 0);
	/* Sequence number (2), primary length (2), redundancy header (2) */
	fst_check(udptl_build_packet(&s, buf, msg, 395) < 0);
	fst_check(udptl_build_packet(&s, buf, msg, 394) > 0);

	/* Sequence number (2), primary length (2), FEC header (4) */
	udptl_init(&s, UDPTL_ERROR_CORRECTION_FEC, 3, 3, rx_handler, NULL);
	fst_check(udptl_build_packet(&s, buf, msg, 393) < 0);
	fst_check(udptl_build_packet(&s, buf, msg, 392) > 0);

	overrun = 0;
	for (i = LOCAL_FAX_MAX_DATAGRAM; i < (int) sizeof(buf); i++) {
		if (buf[i] != GUARD_FILL) {
			overrun++;
		}
	}
	fst_check_int_equals(overrun, 0);
}
FST_TEST_END()

/* Lost packets are recovered from the redundancy entries */
FST_TEST_BEGIN(redundancy_recovers_lost_packets)
{
	rx_log_t log;
	link_result_t res;

	make_packets(20, 120);
	run_link(UDPTL_ERROR_CORRECTION_REDUNDANCY, 0, 2, LOCAL_FAX_MAX_DATAGRAM, 3, &log, &res);

	fst_check(res.dropped > 0);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);
}
FST_TEST_END()

/* Lost packets are recovered from the FEC entries */
FST_TEST_BEGIN(fec_recovers_lost_packets)
{
	rx_log_t log;
	link_result_t res;

	make_packets(20, 120);
	run_link(UDPTL_ERROR_CORRECTION_FEC, 3, 3, LOCAL_FAX_MAX_DATAGRAM, 5, &log, &res);

	fst_check(res.dropped > 0);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);
}
FST_TEST_END()

/* When not every FEC entry fits, the receiver works out which packets an entry covers
   from the number of entries, so a lost packet must never be rebuilt wrongly */
FST_TEST_BEGIN(fec_partial_entries_never_rebuild_wrongly)
{
	rx_log_t log;
	link_result_t res;

	make_packets(60, 180);
	run_link(UDPTL_ERROR_CORRECTION_FEC, 2, 3, LOCAL_FAX_MAX_DATAGRAM, 5, &log, &res);

	fst_check(res.dropped > 0);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.oversize, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.bad_seq, 0);
	fst_check(log.delivered >= TEST_PACKETS - res.dropped);
}
FST_TEST_END()

/* A redundancy depth beyond the transmit history is clamped to it, so no entry is taken
   from a slot which has already been reused, and the receiver accepts every packet */
FST_TEST_BEGIN(redundancy_depth_clamped_to_history)
{
	rx_log_t log;
	link_result_t res;

	make_packets(4, 12);
	run_link(UDPTL_ERROR_CORRECTION_REDUNDANCY, 0, 20, LOCAL_FAX_MAX_DATAGRAM, 4, &log, &res);

	fst_check(res.dropped > 0);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.failed, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.delivered, TEST_PACKETS);
}
FST_TEST_END()

/* The same for an FEC span and entries covering more than the transmit history */
FST_TEST_BEGIN(fec_span_clamped_to_history)
{
	rx_log_t log;
	link_result_t res;

	udptl_state_t s;
	uint8_t buf[LOCAL_FAX_MAX_DATAGRAM];
	int seq;
	int len;
	int ptr;
	int too_wide;

	make_packets(4, 12);

	/* Every packet's FEC entries must cover no more packets than the transmit history holds */
	udptl_init(&s, UDPTL_ERROR_CORRECTION_FEC, 4, 5, rx_handler, NULL);
	too_wide = 0;
	for (seq = 0; seq < TEST_PACKETS; seq++) {
		len = udptl_build_packet(&s, buf, tx_msg[seq], tx_len[seq]);
		fst_check(len > 0);
		/* Sequence number, primary length, primary, then 0x80, 1, span, entries */
		ptr = 2 + 1 + tx_len[seq];
		if (len < ptr + 4 || buf[ptr] != 0x80 || buf[ptr + 1] != 1) {
			fst_fail("malformed FEC header");
			break;
		}
		if (buf[ptr + 2]*buf[ptr + 3] > UDPTL_BUF_MASK) {
			too_wide++;
		}
	}
	fst_check_int_equals(too_wide, 0);

	run_link(UDPTL_ERROR_CORRECTION_FEC, 4, 5, LOCAL_FAX_MAX_DATAGRAM, 7, &log, &res);

	fst_check(res.dropped > 0);
	fst_check_int_equals(res.overrun, 0);
	fst_check_int_equals(res.failed, 0);
	fst_check_int_equals(res.rejected, 0);
	fst_check_int_equals(log.corrupt, 0);
	fst_check_int_equals(log.bad_seq, 0);
	fst_check(log.delivered >= TEST_PACKETS - res.dropped);
}
FST_TEST_END()

}
FST_SUITE_END()

}
FST_END()
