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
 * test_mod_sms.c -- Tests for the mod_sms chatplan and SMS::SEND_MESSAGE events
 *
 */

#include <switch.h>
#include <test/switch_test.h>

/* The chat proto the messages in these tests come from and are delivered to. A helper module
   registers it, along with a chatplan application which counts the chatplan runs. */
#define TEST_PROTO "smstest"

static switch_mutex_t *test_mutex = NULL;
static int chatplan_runs = 0;
static int deliveries = 0;
static int replies = 0;
static int reports = 0;
static char last_report_status[64] = "";

static switch_status_t test_chat_send(switch_event_t *message_event)
{
	switch_mutex_lock(test_mutex);
	deliveries++;
	if (switch_true(switch_event_get_header(message_event, "replying"))) {
		replies++;
	}
	switch_mutex_unlock(test_mutex);

	return SWITCH_STATUS_SUCCESS;
}

SWITCH_STANDARD_CHAT_APP(count_function)
{
	switch_mutex_lock(test_mutex);
	chatplan_runs++;
	switch_mutex_unlock(test_mutex);

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t test_helper_load(switch_loadable_module_interface_t **module_interface, switch_memory_pool_t *pool)
{
	switch_chat_interface_t *chat_interface;
	switch_chat_application_interface_t *chat_app_interface;

	switch_mutex_init(&test_mutex, SWITCH_MUTEX_NESTED, pool);
	*module_interface = switch_loadable_module_create_module_interface(pool, "mod_sms_test_helper");
	SWITCH_ADD_CHAT(chat_interface, TEST_PROTO, test_chat_send);
	SWITCH_ADD_CHAT_APP(chat_app_interface, "smstest_count", "count", "count chatplan runs", count_function, "", SCAF_NONE);

	return SWITCH_STATUS_SUCCESS;
}

static void report_handler(switch_event_t *event)
{
	const char *status = switch_event_get_header(event, "Status");

	switch_mutex_lock(test_mutex);
	reports++;
	switch_copy_string(last_report_status, switch_str_nil(status), sizeof(last_report_status));
	switch_mutex_unlock(test_mutex);
}

static void reset_counters(void)
{
	switch_mutex_lock(test_mutex);
	chatplan_runs = deliveries = replies = reports = 0;
	*last_report_status = '\0';
	switch_mutex_unlock(test_mutex);
}

/* Chat messages are handled on the core chat threads, and delivery reports on the event thread: wait
   until at least the given numbers of deliveries and reports are seen, then a little longer, so that
   any extra delivery or chatplan run shows up. */
static void wait_for(int want_deliveries, int want_reports)
{
	int i;

	for (i = 0; i < 500; i++) {
		int have, have_reports;

		switch_mutex_lock(test_mutex);
		have = deliveries;
		have_reports = reports;
		switch_mutex_unlock(test_mutex);

		if (have >= want_deliveries && have_reports >= want_reports) {
			break;
		}

		switch_sleep(10000);
	}

	switch_sleep(500000);
}

static switch_event_t *new_message(switch_event_types_t event_id, const char *subclass, const char *to)
{
	switch_event_t *event = NULL;

	if (subclass) {
		switch_event_create_subclass(&event, event_id, subclass);
	} else {
		switch_event_create(&event, event_id);
	}
	switch_assert(event);

	switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "proto", TEST_PROTO);
	switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "from", "1000@example.org");
	switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "to", to);
	switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "context", "default");
	switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "type", "text/plain");
	switch_event_add_body(event, "%s", "ping");

	return event;
}

FST_CORE_BEGIN("./conf")
{
	FST_MODULE_BEGIN(mod_sms, mod_sms_test)
	{
		FST_SETUP_BEGIN()
		{
			if (!test_mutex) {
				switch_loadable_module_build_dynamic("mod_sms_test_helper", test_helper_load, NULL, NULL, SWITCH_FALSE);
			}
			switch_event_bind("mod_sms_test", SWITCH_EVENT_CUSTOM, "SMS::DELIVERY_REPORT", report_handler, NULL);
			reset_counters();
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
			switch_event_unbind_callback(report_handler);
		}
		FST_TEARDOWN_END()

		/* The reply runs the chatplan no further: it is delivered once, as is the message itself. */
		FST_TEST_BEGIN(chatplan_reply)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_MESSAGE, NULL, "reply@example.org");

			switch_core_chat_send(TEST_PROTO, event);
			switch_event_destroy(&event);
			wait_for(2, 0);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 2);
			fst_check_int_equals(replies, 1);
		}
		FST_TEST_END()

		/* send, then final: the message is delivered once, and the chatplan runs once. */
		FST_TEST_BEGIN(chatplan_send)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_MESSAGE, NULL, "send@example.org");

			switch_core_chat_send(TEST_PROTO, event);
			switch_event_destroy(&event);
			wait_for(1, 0);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 1);
		}
		FST_TEST_END()

		/* set replaces the dest_proto header while the core still needs its value for the delivery
		   after the chatplan: the message is delivered to the dest_proto it came with. Before the fix,
		   a build with -fsanitize=address reported the use after free here. */
		FST_TEST_BEGIN(chatplan_set_dest_proto)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_MESSAGE, NULL, "setdp@example.org");

			switch_core_chat_send(TEST_PROTO, event);
			switch_event_destroy(&event);
			wait_for(1, 0);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 1);
		}
		FST_TEST_END()

		/* A message fired as an SMS::SEND_MESSAGE event is delivered without the chatplan, and reported. */
		FST_TEST_BEGIN(send_message_event)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "esl@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", TEST_PROTO);
			switch_event_fire(&event);
			wait_for(1, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 1);
			fst_check_string_equals(last_report_status, "Accepted");
		}
		FST_TEST_END()

		/* The same, when the event already asks to skip the chatplan. */
		FST_TEST_BEGIN(send_message_event_skip)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "esl@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", TEST_PROTO);
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "skip_global_process", "true");
			switch_event_fire(&event);
			wait_for(1, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 1);
			fst_check_string_equals(last_report_status, "Accepted");
		}
		FST_TEST_END()

		/* Without process_chatplan, skip_global_process set to false by the sender does not take the
		   message to the chatplan either. It used to, and a send there then ran the chatplan again
		   for ever. */
		FST_TEST_BEGIN(send_message_event_skip_false)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "send@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", TEST_PROTO);
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "skip_global_process", "false");
			switch_event_fire(&event);
			wait_for(1, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 1);
		}
		FST_TEST_END()

		/* Without process_chatplan, an event for the GLOBAL_SMS dest_proto does not run the chatplan,
		   so there is nothing it can be delivered to. */
		FST_TEST_BEGIN(send_message_event_global_no_chatplan)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "send@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", "GLOBAL_SMS");
			switch_event_fire(&event);
			wait_for(0, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 0);
			fst_check_int_equals(reports, 1);
		}
		FST_TEST_END()

		/* With process_chatplan, the event runs the chatplan of its context once, and the send there
		   delivers it once to the proto it names. Each pass through the core is reported: the event
		   itself, and the message the send queued. */
		FST_TEST_BEGIN(send_message_event_chatplan)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "send@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", "GLOBAL_SMS");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_fire(&event);
			wait_for(1, 2);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 2);
			fst_check_string_equals(last_report_status, "Accepted");
		}
		FST_TEST_END()

		/* The send in the chatplan must not run the chatplan again, even when the event came with
		   skip_global_process set to false. */
		FST_TEST_BEGIN(send_message_event_chatplan_no_loop)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "send@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", "GLOBAL_SMS");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "skip_global_process", "false");
			switch_event_fire(&event);
			wait_for(1, 2);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 2);
		}
		FST_TEST_END()

		/* skip_global_process set to true wins over process_chatplan. */
		FST_TEST_BEGIN(send_message_event_chatplan_skip_wins)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "esl@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", TEST_PROTO);
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "skip_global_process", "true");
			switch_event_fire(&event);
			wait_for(1, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 1);
		}
		FST_TEST_END()

		/* The chatplan of the context the event names runs: in the default context this message
		   would only be counted, and not delivered. */
		FST_TEST_BEGIN(send_message_event_chatplan_context)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "plain@example.org");

			switch_event_del_header(event, "context");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "context", "other");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", "GLOBAL_SMS");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_fire(&event);
			wait_for(1, 2);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 2);
		}
		FST_TEST_END()

		/* A fire in the chatplan fires the message again, which is then delivered without the
		   chatplan: process_chatplan is used up by the first pass. */
		FST_TEST_BEGIN(send_message_event_chatplan_fire)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "fire@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", TEST_PROTO);
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_fire(&event);
			wait_for(1, 2);

			fst_check_int_equals(chatplan_runs, 1);
			fst_check_int_equals(deliveries, 1);
			fst_check_int_equals(reports, 2);
		}
		FST_TEST_END()

		/* A delivery report never runs the chatplan, nor is it delivered again. */
		FST_TEST_BEGIN(send_message_event_chatplan_report)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "send@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", "GLOBAL_SMS");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "Nonblocking-Delivery", "true");
			switch_event_fire(&event);
			wait_for(0, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 0);
			fst_check_int_equals(reports, 1);
			fst_check_string_equals(last_report_status, "Accepted");
		}
		FST_TEST_END()

		/* The same for the report of a blocking delivery. */
		FST_TEST_BEGIN(send_message_event_chatplan_report_blocking)
		{
			switch_event_t *event = new_message(SWITCH_EVENT_CUSTOM, "SMS::SEND_MESSAGE", "send@example.org");

			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "dest_proto", "GLOBAL_SMS");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "process_chatplan", "true");
			switch_event_add_header_string(event, SWITCH_STACK_BOTTOM, "Delivery-Failure", "false");
			switch_event_fire(&event);
			wait_for(0, 1);

			fst_check_int_equals(chatplan_runs, 0);
			fst_check_int_equals(deliveries, 0);
			fst_check_int_equals(reports, 1);
			fst_check_string_equals(last_report_status, "Success");
		}
		FST_TEST_END()
	}
	FST_MODULE_END()
}
FST_CORE_END()
