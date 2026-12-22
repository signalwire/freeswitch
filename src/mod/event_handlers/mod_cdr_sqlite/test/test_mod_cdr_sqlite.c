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
 * test_mod_cdr_sqlite.c -- tests for mod_cdr_sqlite
 *
 */

#include <switch.h>
#include <test/switch_test.h>

#define CDR_TEST_DB "cdr_test"
#define CDR_TEST_TIMEOUT_US (5 * 1000000)

/* A caller name holding both quote characters, a closing parenthesis, a statement separator and a comment */
#define CDR_TEST_NAME "x\"',0);CREATE TABLE cdr_extra(a);--"

#define CDR_TEMPLATE_DOUBLE_QUOTED \
	"\"${caller_id_name}\",\"${caller_id_number}\",\"${destination_number}\",\"${context}\"," \
	"\"${start_stamp}\",\"${answer_stamp}\",\"${end_stamp}\",${duration},${billsec}," \
	"\"${hangup_cause}\",\"${uuid}\",\"${bleg_uuid}\",\"${accountcode}\""

/* CDR_TEMPLATE_DOUBLE_QUOTED with "tpl:" before the caller name, so a stored row shows that this template was used */
#define CDR_TEMPLATE_DOUBLE_QUOTED_MARKED \
	"\"tpl:${caller_id_name}\",\"${caller_id_number}\",\"${destination_number}\",\"${context}\"," \
	"\"${start_stamp}\",\"${answer_stamp}\",\"${end_stamp}\",${duration},${billsec}," \
	"\"${hangup_cause}\",\"${uuid}\",\"${bleg_uuid}\",\"${accountcode}\""

#define CDR_TEMPLATE_SINGLE_QUOTED \
	"'${caller_id_name}','${caller_id_number}','${destination_number}','${context}'," \
	"'${start_stamp}','${answer_stamp}','${end_stamp}',${duration},${billsec}," \
	"'${hangup_cause}','${uuid}','${bleg_uuid}','${accountcode}'"

#define CDR_TEMPLATE_SINGLE_QUOTED_SQL_ESCAPE \
	"'${sql_escape(${caller_id_name})}','${caller_id_number}','${destination_number}','${context}'," \
	"'${start_stamp}','${answer_stamp}','${end_stamp}',${duration},${billsec}," \
	"'${hangup_cause}','${uuid}','${bleg_uuid}','${accountcode}'"

#define CDR_TEMPLATE_UNQUOTED \
	"${caller_id_name},${caller_id_number},${destination_number},${context}," \
	"${start_stamp},${answer_stamp},${end_stamp},${duration},${billsec}," \
	"${hangup_cause},${uuid},${bleg_uuid},${accountcode}"

#define CDR_CONF_FMT \
	"<document type=\"freeswitch/xml\"><section name=\"configuration\">" \
	"<configuration name=\"cdr_sqlite.conf\"><settings>" \
	"<param name=\"db-name\" value=\"" CDR_TEST_DB "\"/>" \
	"<param name=\"db-table\" value=\"%s\"/>" \
	"<param name=\"default-template\" value=\"test\"/>" \
	"</settings><templates><template name=\"test\"%s%s%s>%s</template></templates>" \
	"</configuration></section></document>"

typedef struct {
	int rows;
	int extra_tables;
	char caller_id_name[256];
} cdr_result_t;

static char *cdr_conf_xml = NULL;

/* Serves cdr_sqlite.conf from cdr_conf_xml, so each test loads the module with its own template */
static switch_xml_t cdr_conf_search(const char *section, const char *tag_name, const char *key_name, const char *key_value,
									switch_event_t *params, void *user_data)
{
	if (!cdr_conf_xml || zstr(key_value) || strcmp(key_value, "cdr_sqlite.conf")) {
		return NULL;
	}

	return switch_xml_parse_str_dynamic(cdr_conf_xml, SWITCH_TRUE);
}

/* Runs sql (a format with one %q argument) and returns the first column of the first row as an integer, -1 on error */
static int cdr_query_int(switch_cache_db_handle_t *dbh, const char *fmt, const char *arg)
{
	char buf[32] = "";
	char *sql = switch_mprintf(fmt, arg);
	int n = -1;

	if (sql && switch_cache_db_execute_sql2str(dbh, sql, buf, sizeof(buf), NULL)) {
		n = atoi(buf);
	}

	switch_safe_free(sql);

	return n;
}

/* Loads mod_cdr_sqlite with one template writing to table, places one call with CDR_TEST_NAME as caller name,
   waits for the call to end and its CDR row to appear, then reads back what was stored. */
static switch_status_t cdr_write_one(const char *table, const char *escape, const char *tpl, cdr_result_t *result)
{
	switch_status_t status = SWITCH_STATUS_FALSE;
	switch_xml_binding_t *binding = NULL;
	switch_cache_db_handle_t *dbh = NULL;
	switch_core_session_t *session = NULL;
	switch_call_cause_t cause = SWITCH_CAUSE_NONE;
	switch_time_t deadline;
	const char *err = NULL;
	char *sql = NULL;
	int loaded = 0;

	memset(result, 0, sizeof(*result));
	result->rows = -1;
	result->extra_tables = -1;

	if (switch_cache_db_get_db_handle_dsn(&dbh, CDR_TEST_DB) != SWITCH_STATUS_SUCCESS) {
		goto end;
	}

	if ((sql = switch_mprintf("DROP TABLE IF EXISTS %q", table))) {
		switch_cache_db_execute_sql(dbh, sql, NULL);
		switch_safe_free(sql);
	}

	switch_cache_db_execute_sql(dbh, (char *) "DROP TABLE IF EXISTS cdr_extra", NULL);

	if (!(cdr_conf_xml = switch_mprintf(CDR_CONF_FMT, table, escape ? " escape=\"" : "", escape ? escape : "", escape ? "\"" : "", tpl))) {
		goto end;
	}

	if (switch_xml_bind_search_function_ret(cdr_conf_search, switch_xml_parse_section_string("configuration"), NULL, &binding) != SWITCH_STATUS_SUCCESS) {
		goto end;
	}

	if (switch_loadable_module_load_module(SWITCH_GLOBAL_dirs.mod_dir, (char *) "mod_cdr_sqlite", SWITCH_TRUE, &err) != SWITCH_STATUS_SUCCESS) {
		goto end;
	}

	loaded = 1;

	if (switch_ivr_originate(NULL, &session, &cause, "null/+15553334444", 2, NULL, CDR_TEST_NAME, "1000", NULL, NULL, SOF_NONE, NULL, NULL) != SWITCH_STATUS_SUCCESS || !session) {
		goto end;
	}

	switch_channel_hangup(switch_core_session_get_channel(session), SWITCH_CAUSE_NORMAL_CLEARING);
	switch_core_session_rwunlock(session);

	/* the row is written while the session is reporting; wait for both the row and the end of the session */
	deadline = switch_micro_time_now() + CDR_TEST_TIMEOUT_US;

	while (switch_micro_time_now() < deadline) {
		result->rows = cdr_query_int(dbh, "SELECT count(*) FROM %q", table);

		if (result->rows >= 1 && switch_core_session_count() == 0) {
			break;
		}

		switch_yield(20000);
	}

	/* the call has not ended: fail instead of reading back a partial result */
	if (switch_core_session_count() != 0) {
		goto end;
	}

	if ((sql = switch_mprintf("SELECT caller_id_name FROM %q", table))) {
		switch_cache_db_execute_sql2str(dbh, sql, result->caller_id_name, sizeof(result->caller_id_name), NULL);
		switch_safe_free(sql);
	}

	result->extra_tables = cdr_query_int(dbh, "SELECT count(*) FROM sqlite_master WHERE name = '%q'", "cdr_extra");

	status = SWITCH_STATUS_SUCCESS;

  end:

	if (loaded) {
		switch_loadable_module_unload_module(SWITCH_GLOBAL_dirs.mod_dir, (char *) "mod_cdr_sqlite", SWITCH_FALSE, &err);
	}

	if (binding) {
		switch_xml_unbind_search_function(&binding);
	}

	switch_safe_free(cdr_conf_xml);

	if (dbh) {
		switch_cache_db_release_db_handle(&dbh);
	}

	return status;
}

FST_CORE_DB_BEGIN("./conf")
{
	FST_SUITE_BEGIN(mod_cdr_sqlite)
	{
		FST_SETUP_BEGIN()
		{
			fst_requires_module("mod_loopback");
			fst_requires_module("mod_commands");
		}
		FST_SETUP_END()

		FST_TEARDOWN_BEGIN()
		{
		}
		FST_TEARDOWN_END()

		FST_TEST_BEGIN(escape_double_quoted_template)
		{
			cdr_result_t result;

			fst_xcheck(cdr_write_one("cdr_double", "double", CDR_TEMPLATE_DOUBLE_QUOTED, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()

		FST_TEST_BEGIN(escape_single_quoted_template)
		{
			cdr_result_t result;

			fst_xcheck(cdr_write_one("cdr_single", "single", CDR_TEMPLATE_SINGLE_QUOTED, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()

		FST_TEST_BEGIN(escape_literal_unquoted_template)
		{
			cdr_result_t result;

			fst_xcheck(cdr_write_one("cdr_literal", "literal", CDR_TEMPLATE_UNQUOTED, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()

		FST_TEST_BEGIN(escape_default_uses_double)
		{
			cdr_result_t result;

			/* no escape attribute: the template is loaded and runs as "double" */
			fst_xcheck(cdr_write_one("cdr_default", NULL, CDR_TEMPLATE_DOUBLE_QUOTED_MARKED, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, "tpl:" CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()

		FST_TEST_BEGIN(escape_empty_uses_double)
		{
			cdr_result_t result;

			/* an empty escape value: the template is loaded and runs as "double" */
			fst_xcheck(cdr_write_one("cdr_empty", "", CDR_TEMPLATE_DOUBLE_QUOTED_MARKED, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, "tpl:" CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()

		FST_TEST_BEGIN(escape_unknown_uses_double)
		{
			cdr_result_t result;

			/* an unknown escape value: the template is loaded and runs as "double" */
			fst_xcheck(cdr_write_one("cdr_unknown", "quoted", CDR_TEMPLATE_DOUBLE_QUOTED_MARKED, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, "tpl:" CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()

		FST_TEST_BEGIN(escape_none_template_escapes_itself)
		{
			cdr_result_t result;

			/* values are inserted unchanged, so the escaping done by sql_escape in the template is not repeated */
			fst_xcheck(cdr_write_one("cdr_none", "none", CDR_TEMPLATE_SINGLE_QUOTED_SQL_ESCAPE, &result) == SWITCH_STATUS_SUCCESS, "call placed with the module loaded");
			fst_xcheck(result.rows == 1, "exactly one CDR row written");
			fst_check_string_equals(result.caller_id_name, CDR_TEST_NAME);
			fst_xcheck(result.extra_tables == 0, "caller name text stored as data only");
		}
		FST_TEST_END()
	}
	FST_SUITE_END()
}
FST_CORE_END()
