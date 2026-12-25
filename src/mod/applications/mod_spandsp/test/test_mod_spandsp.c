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
 * test_mod_spandsp.c -- Functional tests for FAX with mod_spandsp
 *
 */

#include <switch.h>
#include <test/switch_test.h>
#include <tiffio.h>

#define FAX_TIMEOUT_SEC	90

typedef struct {
	switch_mutex_t *mutex;
	int tx_done;
	int rx_done;
	int tx_success;
	int rx_success;
	char tx_t38_status[32];
	char rx_t38_status[32];
	char tx_result[128];
	char rx_result[128];
} fax_results_t;

static fax_results_t results;

static void fax_result_handler(switch_event_t *event)
{
	const char *subclass = switch_event_get_header(event, "Event-Subclass");
	const char *success = switch_event_get_header(event, "fax-success");
	const char *t38_status = switch_event_get_header(event, "fax-t38-status");
	const char *result = switch_event_get_header(event, "fax-result-text");

	if (zstr(subclass)) {
		return;
	}

	switch_mutex_lock(results.mutex);
	if (!strcmp(subclass, "spandsp::txfaxresult")) {
		results.tx_success = (success && !strcmp(success, "1"));
		switch_set_string(results.tx_t38_status, switch_str_nil(t38_status));
		switch_set_string(results.tx_result, switch_str_nil(result));
		results.tx_done = 1;
	} else if (!strcmp(subclass, "spandsp::rxfaxresult")) {
		results.rx_success = (success && !strcmp(success, "1"));
		switch_set_string(results.rx_t38_status, switch_str_nil(t38_status));
		switch_set_string(results.rx_result, switch_str_nil(result));
		results.rx_done = 1;
	}
	switch_mutex_unlock(results.mutex);
}

/* A one page, 1728 pixel wide, bilevel TIFF/F file to send */
static switch_status_t make_test_page(const char *path)
{
	TIFF *tif;
	uint8_t row[1728/8];
	int rows = 200;
	int y;
	int x;

	if (!(tif = TIFFOpen(path, "w"))) {
		return SWITCH_STATUS_FALSE;
	}
	TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, 1728);
	TIFFSetField(tif, TIFFTAG_IMAGELENGTH, rows);
	TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 1);
	TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
	TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_CCITTFAX3);
	TIFFSetField(tif, TIFFTAG_GROUP3OPTIONS, 0);
	TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISWHITE);
	TIFFSetField(tif, TIFFTAG_FILLORDER, FILLORDER_LSB2MSB);
	TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
	TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, rows);
	TIFFSetField(tif, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
	TIFFSetField(tif, TIFFTAG_XRESOLUTION, 204.0f);
	TIFFSetField(tif, TIFFTAG_YRESOLUTION, 98.0f);
	TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_PAGE);
	TIFFSetField(tif, TIFFTAG_PAGENUMBER, 0, 1);
	for (y = 0; y < rows; y++) {
		for (x = 0; x < (int) sizeof(row); x++) {
			row[x] = ((x + y/8) & 1) ? 0xF0 : 0x00;
		}
		if (TIFFWriteScanline(tif, row, y, 0) < 0) {
			TIFFClose(tif);
			return SWITCH_STATUS_FALSE;
		}
	}
	TIFFWriteDirectory(tif);
	TIFFClose(tif);
	return SWITCH_STATUS_SUCCESS;
}

/* Send a page from the profile fax-a to the extension rxfax_t38 on the profile fax-b, with the
   given variables on the sender, and wait for both ends to report a result. Returns
   SWITCH_STATUS_FALSE if the call could not be started. */
static switch_status_t run_t38_fax(const char *tx_vars, switch_memory_pool_t *pool)
{
	const char *local_ip_v4 = switch_core_get_variable("local_ip_v4");
	const char *tx_file = switch_core_sprintf(pool, "%s%stest_mod_spandsp_tx.tif", SWITCH_GLOBAL_dirs.temp_dir, SWITCH_PATH_SEPARATOR);
	switch_stream_handle_t stream = { 0 };
	switch_status_t status;
	char *args;
	int i;

	memset(&results, 0, sizeof(results));
	switch_mutex_init(&results.mutex, SWITCH_MUTEX_NESTED, pool);

	if (make_test_page(tx_file) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	args = switch_core_sprintf(pool, "{%s}sofia/fax-a/rxfax_t38@%s:55080 &txfax(%s)", tx_vars, local_ip_v4, tx_file);
	SWITCH_STANDARD_STREAM(stream);
	switch_api_execute("originate", args, NULL, &stream);
	status = (stream.data && !strncmp((char *) stream.data, "+OK", 3)) ? SWITCH_STATUS_SUCCESS : SWITCH_STATUS_FALSE;
	switch_safe_free(stream.data);

	for (i = 0; i < FAX_TIMEOUT_SEC*10; i++) {
		int done;

		switch_mutex_lock(results.mutex);
		done = (results.tx_done && results.rx_done);
		switch_mutex_unlock(results.mutex);
		if (done) {
			break;
		}
		switch_sleep(100 * 1000);
	}

	SWITCH_STANDARD_STREAM(stream);
	switch_api_execute("hupall", "NORMAL_CLEARING", NULL, &stream);
	switch_safe_free(stream.data);
	switch_sleep(500 * 1000);
	unlink(tx_file);
	return status;
}

FST_CORE_EX_BEGIN("./conf", SCF_VG | SCF_USE_SQL)
{
	FST_MODULE_BEGIN(mod_spandsp, mod_spandsp_test)
	{
		FST_SETUP_BEGIN()
		{
			fst_requires_module("mod_sofia");
			switch_event_bind("test_mod_spandsp", SWITCH_EVENT_CUSTOM, "spandsp::txfaxresult", fax_result_handler, NULL);
			switch_event_bind("test_mod_spandsp", SWITCH_EVENT_CUSTOM, "spandsp::rxfaxresult", fax_result_handler, NULL);
		}
		FST_SETUP_END()

		/* The sender requests T.38 version 0, as before. */
		FST_TEST_BEGIN(t38_fax_version_0)
		{
			fst_xcheck(run_t38_fax("fax_enable_t38=true,fax_enable_t38_request=true,fax_use_ecm=true,fax_verbose=false", fst_pool) == SWITCH_STATUS_SUCCESS, "the FAX call must start");

			fst_xcheck(results.tx_done, "txfax must report a result");
			fst_xcheck(results.rx_done, "rxfax must report a result");
			fst_xcheck(results.tx_success, switch_core_sprintf(fst_pool, "txfax must succeed: %s", results.tx_result));
			fst_xcheck(results.rx_success, switch_core_sprintf(fst_pool, "rxfax must succeed: %s", results.rx_result));
			fst_check_string_equals(results.tx_t38_status, "negotiated");
			fst_check_string_equals(results.rx_t38_status, "negotiated");
		}
		FST_TEST_END()

		/* The sender requests T.38 version 3, and the receiver accepts it. Both ends must then run
		   version 3: the receiver, where the far end requested T.38, as well as the sender. */
		FST_TEST_BEGIN(t38_fax_version_3_requested_by_far_end)
		{
			fst_xcheck(run_t38_fax("fax_enable_t38=true,fax_enable_t38_request=true,fax_t38_version=3,fax_use_ecm=true,fax_verbose=false", fst_pool) == SWITCH_STATUS_SUCCESS, "the FAX call must start");

			fst_xcheck(results.tx_done, "txfax must report a result");
			fst_xcheck(results.rx_done, "rxfax must report a result");
			fst_xcheck(results.tx_success, switch_core_sprintf(fst_pool, "txfax must succeed: %s", results.tx_result));
			fst_xcheck(results.rx_success, switch_core_sprintf(fst_pool, "rxfax must succeed: %s", results.rx_result));
			fst_check_string_equals(results.tx_t38_status, "negotiated");
			fst_check_string_equals(results.rx_t38_status, "negotiated");
		}
		FST_TEST_END()

		FST_TEARDOWN_BEGIN()
		{
			switch_event_unbind_callback(fax_result_handler);
		}
		FST_TEARDOWN_END()
	}
	FST_MODULE_END()
}
FST_CORE_END()
