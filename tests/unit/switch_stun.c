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
* Dmitry Verenitsin <morbit85@gmail.com>
*
* switch_stun.c -- tests STUN (https://www.rfc-editor.org/rfc/rfc5389).
*/


#include <switch.h>
#include <switch_stun.h>
#include <test/switch_test.h>

/* STUN server for the lookup tests. The settings are filled in by a test before stun_server_start(). */
typedef struct {
	/* Settings */
	int challenge;				/* answer requests without a valid signature with 401 */
	int stale;					/* the number of signed requests to answer with 438 */
	int sign;					/* sign the success response */
	int duplicate;				/* send each 401 response twice */
	int oversized_realm;		/* send REALM with this length and without a value */
	int empty_realm;			/* send an empty REALM in the last bytes of a 1500 byte response */
	int truncate;				/* the number of bytes missing at the end of the success response */
	const char *nonce;			/* sent in a 401 response, a signed request has to carry the last nonce sent */
	const char *stale_nonce;	/* sent in a 438 response */

	/* Results */
	int requests;
	int signed_requests;
	int first_request_len;
	char *ip;
	switch_port_t port;
	char *err;

	/* The address of the server */
	char server_ip[64];
	switch_port_t server_port;

	const char *current_nonce;
	uint8_t key[SWITCH_MD5_DIGESTSIZE];
	switch_socket_t *sock;
	switch_sockaddr_t *from;
	switch_thread_t *thread;
	volatile int running;
} stun_server_t;

#define STUN_SERVER_REALM "example.org"

static void stun_server_add_attribute(switch_stun_packet_t *packet, uint16_t type, const void *value, uint16_t len)
{
	uint16_t length = ntohs(packet->header.length);
	switch_stun_packet_attribute_t *attr = (switch_stun_packet_attribute_t *)((uint8_t *)packet->first_attribute + length);

	attr->type = htons(type);
	attr->length = htons(len);
	memcpy(attr->value, value, len);
	packet->header.length = htons((uint16_t)(length + 4 + ((len + 3) & ~3)));
}

/* Adds an attribute header with the length and no value after it */
static void stun_server_add_attribute_header(switch_stun_packet_t *packet, uint16_t type, uint16_t len)
{
	uint16_t length = ntohs(packet->header.length);
	switch_stun_packet_attribute_t *attr = (switch_stun_packet_attribute_t *)((uint8_t *)packet->first_attribute + length);

	attr->type = htons(type);
	attr->length = htons(len);
	packet->header.length = htons((uint16_t)(length + 4));
}

static void stun_server_add_error(stun_server_t *server, switch_stun_packet_t *packet, uint8_t number)
{
	static const uint8_t filler[1500] = { 0 };
	uint8_t code[4] = { 0, 0, 4, 0 };

	code[3] = number;
	stun_server_add_attribute(packet, SWITCH_STUN_ATTR_ERROR_CODE, code, sizeof(code));
	stun_server_add_attribute(packet, SWITCH_STUN_ATTR_NONCE, server->current_nonce, (uint16_t)strlen(server->current_nonce));

	if (server->oversized_realm) {
		stun_server_add_attribute_header(packet, SWITCH_STUN_ATTR_REALM, (uint16_t)server->oversized_realm);
	} else if (server->empty_realm) {
		/* What is left of 1500 bytes without the headers of the packet and of the two attributes */
		uint16_t len = (uint16_t)(1500 - SWITCH_STUN_PACKET_MIN_LEN - ntohs(packet->header.length) - 4 - 4);

		stun_server_add_attribute(packet, SWITCH_STUN_ATTR_SOFTWARE, filler, len);
		stun_server_add_attribute_header(packet, SWITCH_STUN_ATTR_REALM, 0);
	} else {
		stun_server_add_attribute(packet, SWITCH_STUN_ATTR_REALM, STUN_SERVER_REALM, (uint16_t)strlen(STUN_SERVER_REALM));
	}
}

static int stun_server_nonce_matches(stun_server_t *server, switch_stun_packet_t *packet)
{
	switch_stun_packet_attribute_t *attr;
	void *end = packet->first_attribute + packet->header.length;

	switch_stun_packet_first_attribute(packet, attr);

	do {
		if (attr->type == SWITCH_STUN_ATTR_NONCE) {
			return attr->length == strlen(server->current_nonce) && !memcmp(attr->value, server->current_nonce, attr->length);
		}
	} while (switch_stun_packet_next_attribute(attr, end));

	return 0;
}

static void *SWITCH_THREAD_FUNC stun_server_thread(switch_thread_t *thread, void *obj)
{
	stun_server_t *server = (stun_server_t *)obj;

	while (server->running) {
		uint8_t in[1500] = { 0 };
		uint8_t out[1500] = { 0 };
		char host[64] = "";
		switch_size_t bytes = sizeof(in);
		switch_status_t integrity;
		switch_stun_packet_t *request;
		switch_stun_packet_t *response;
		int copies = 1;

		if (switch_socket_recvfrom(server->from, server->sock, 0, (char *)in, &bytes) != SWITCH_STATUS_SUCCESS || !bytes) {
			continue;
		}

		integrity = switch_stun_packet_verify_integrity_key(in, (uint32_t)bytes, server->key, sizeof(server->key));
		request = (switch_stun_packet_t *)in;

		/* switch_stun_packet_parse() takes no packets without attributes */
		if (bytes != SWITCH_STUN_PACKET_MIN_LEN && !(request = switch_stun_packet_parse(in, (uint32_t)bytes))) {
			continue;
		}

		if (!server->requests++) {
			server->first_request_len = (int)bytes;
		}

		if (integrity != SWITCH_STATUS_NOTFOUND) {
			server->signed_requests++;
		}

		if (server->challenge && integrity != SWITCH_STATUS_SUCCESS) {
			response = switch_stun_packet_build_header(SWITCH_STUN_BINDING_ERROR_RESPONSE, request->header.id, out);
			server->current_nonce = server->nonce;
			stun_server_add_error(server, response, 1);

			if (server->duplicate) {
				copies = 2;
			}
		} else if (server->challenge && (server->stale > 0 || !stun_server_nonce_matches(server, request))) {
			response = switch_stun_packet_build_header(SWITCH_STUN_BINDING_ERROR_RESPONSE, request->header.id, out);
			server->stale--;
			server->current_nonce = server->stale_nonce;
			stun_server_add_error(server, response, 38);
		} else {
			response = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, request->header.id, out);
			switch_get_addr(host, sizeof(host), server->from);
			switch_stun_packet_attribute_add_xor_binded_address(response, host, switch_sockaddr_get_port(server->from), AF_INET);

			if (server->sign) {
				switch_stun_packet_attribute_add_integrity_key(response, server->key, sizeof(server->key));
			}

			switch_stun_packet_attribute_add_fingerprint(response);
		}

		while (copies--) {
			bytes = switch_stun_packet_length(response);

			if (response->header.type == htons(SWITCH_STUN_BINDING_RESPONSE)) {
				bytes -= server->truncate;
			}

			switch_socket_sendto(server->sock, server->from, 0, (char *)out, &bytes);
		}
	}

	return NULL;
}

/* Starts a server that accepts the user "user" with the password */
static switch_status_t stun_server_start(stun_server_t *server, const char *password, switch_memory_pool_t *pool)
{
	switch_sockaddr_t *addr = NULL;
	char *credentials = switch_core_sprintf(pool, "user:%s:%s", STUN_SERVER_REALM, password);

	switch_md5(server->key, credentials, strlen(credentials));
	server->current_nonce = "";
	server->running = 1;
	switch_find_local_ip(server->server_ip, sizeof(server->server_ip), NULL, AF_INET);

	if (switch_sockaddr_create(&server->from, pool) != SWITCH_STATUS_SUCCESS ||
		switch_sockaddr_info_get(&addr, server->server_ip, SWITCH_UNSPEC, 0, 0, pool) != SWITCH_STATUS_SUCCESS ||
		switch_socket_create(&server->sock, AF_INET, SOCK_DGRAM, 0, pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_socket_bind(server->sock, addr) != SWITCH_STATUS_SUCCESS ||
		switch_socket_addr_get(&addr, SWITCH_FALSE, server->sock) != SWITCH_STATUS_SUCCESS ||
		switch_socket_timeout_set(server->sock, 100000) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	server->server_port = switch_sockaddr_get_port(addr);

	return switch_thread_create(&server->thread, NULL, stun_server_thread, server, pool);
}

static void stun_server_stop(stun_server_t *server)
{
	switch_status_t status;

	server->running = 0;

	if (server->thread) {
		switch_thread_join(&status, server->thread);
	}

	if (server->sock) {
		switch_socket_close(server->sock);
	}
}

/* Runs switch_stun_lookup_auth() with the username and the password against a server that accepts "user" with server_password */
static switch_status_t stun_server_lookup(stun_server_t *server, const char *server_password, const char *username, const char *password, switch_memory_pool_t *pool)
{
	switch_status_t status = stun_server_start(server, server_password, pool);

	if (status == SWITCH_STATUS_SUCCESS) {
		server->ip = server->server_ip;
		status = switch_stun_lookup_auth(&server->ip, &server->port, server->server_ip, server->server_port, username, password, &server->err, pool);
	}

	stun_server_stop(server);

	return status;
}

/* Parses a configuration file with the given lines, where $${stun_test_server} is "stun:ip:port" of the server.
   Returns the text left of the file after the preprocessing, or NULL. */
static char *stun_server_preprocess(stun_server_t *server, const char *lines, switch_memory_pool_t *pool)
{
	char *path = switch_core_sprintf(pool, "%s%sstun_set_test.xml", SWITCH_GLOBAL_dirs.temp_dir, SWITCH_PATH_SEPARATOR);
	char *text = NULL;
	FILE *file = fopen(path, "w");
	switch_xml_t xml;

	if (!file) {
		return NULL;
	}

	fputs("<document>\n", file);
	fputs(lines, file);
	fputs("</document>\n", file);
	fclose(file);

	switch_core_set_variable("stun_test_server", switch_core_sprintf(pool, "stun:%s:%d", server->server_ip, server->server_port));

	if ((xml = switch_xml_parse_file(path))) {
		char buf[1024] = "";

		if ((file = fopen(xml->free_path, "r"))) {
			size_t len = fread(buf, 1, sizeof(buf) - 1, file);

			buf[len] = '\0';
			text = switch_core_strdup(pool, buf);
			fclose(file);
		}

		switch_xml_free(xml);
	}

	remove(path);

	return text;
}

FST_CORE_BEGIN("./conf_stun")
{
FST_SUITE_BEGIN(switch_stun)
{
FST_SETUP_BEGIN()
{
}
FST_SETUP_END()

FST_TEARDOWN_BEGIN()
{
}
FST_TEARDOWN_END()

	FST_TEST_BEGIN(test_stun_add_binded_address_ipv6)
	{
		/*
		 * Encode an IPv6 XOR-MAPPED-ADDRESS attribute and verify the
		 * attribute type, length, address family, and the raw 16-byte
		 * address payload at its expected offset inside the value.
		 */
		uint8_t buf[512];
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		const char *ipv6_str = "2001:db8::dead:beef";
		uint8_t expected[16];
		uint8_t *value_bytes;

		memset(buf, 0, sizeof(buf));
		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);
		fst_xcheck(inet_pton(AF_INET6, ipv6_str, expected) == 1, "test IPv6 literal parses");

		switch_stun_packet_attribute_add_binded_address(packet, (char *)ipv6_str, 12345, AF_INET6);

		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		fst_xcheck(ntohs(attr->type) == SWITCH_STUN_ATTR_XOR_MAPPED_ADDRESS, "attribute type is XOR_MAPPED_ADDRESS");
		fst_xcheck(ntohs(attr->length) == 20, "attribute length is 20 for IPv6");

		/* Attribute value layout: wasted(1) + family(1) + port(2) + address(16). */
		value_bytes = (uint8_t *)attr->value;
		fst_xcheck(value_bytes[1] == 2, "attribute family byte is 2 for IPv6");
		fst_xcheck(memcmp(value_bytes + 4, expected, 16) == 0, "16-byte IPv6 address written at offset 4 of attribute value");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_add_xor_binded_address_ipv6)
	{
		/*
		 * Encode then decode an IPv6 XOR-MAPPED-ADDRESS attribute and
		 * confirm the round-trip recovers the original IPv6 string —
		 * the write path must XOR the address with the transaction ID
		 * symmetrically to the read path.
		 */
		uint8_t buf[512];
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		const char *ipv6_str = "2001:db8::dead:beef";
		char out_ip[64] = { 0 };
		uint16_t out_port = 0;

		memset(buf, 0, sizeof(buf));
		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);

		switch_stun_packet_attribute_add_xor_binded_address(packet, (char *)ipv6_str, 12345, AF_INET6);

		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		fst_xcheck(ntohs(attr->type) == SWITCH_STUN_ATTR_XOR_MAPPED_ADDRESS, "attribute type is XOR_MAPPED_ADDRESS");
		fst_xcheck(ntohs(attr->length) == 20, "attribute length is 20 for IPv6");

		switch_stun_packet_attribute_get_xor_mapped_address(attr, &packet->header, out_ip, sizeof(out_ip), &out_port);
		fst_check_string_equals(out_ip, ipv6_str);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_get_xor_mapped_address_short_ipv6)
	{
		/*
		 * An XOR-MAPPED-ADDRESS attribute whose family byte claims IPv6 (2)
		 * but whose value is only the 8-byte IPv4 size must be rejected:
		 * switch_stun_packet_attribute_get_xor_mapped_address must not read
		 * or XOR a 20-byte IPv6 address out of the 8-byte value. The packet
		 * is routed through switch_stun_packet_parse first so the attribute
		 * length is in host byte order, as the live callers see it.
		 */
		uint8_t buf[512] = { 0 };
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		char out_ip[64];
		uint16_t out_port = 0xffff;
		uint8_t ret;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);

		/* Value layout: wasted(1) + family(1) + port(2) + address(4) = 8 bytes. */
		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		attr->type = htons(SWITCH_STUN_ATTR_XOR_MAPPED_ADDRESS);
		attr->length = htons(8);
		attr->value[0] = 0;	/* wasted */
		attr->value[1] = 2;	/* family byte claims IPv6 */
		attr->value[2] = 0;
		attr->value[3] = 0;
		attr->value[4] = 0x01;
		attr->value[5] = 0x02;
		attr->value[6] = 0x03;
		attr->value[7] = 0x04;
		packet->header.length = htons(4 + 8);

		packet = switch_stun_packet_parse(buf, 20 + 4 + 8);
		fst_requires(packet != NULL);

		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		fst_xcheck(attr->length == 8, "parse accepts the 8-byte family-2 XOR-MAPPED-ADDRESS attribute");

		memset(out_ip, 'x', sizeof(out_ip));
		ret = switch_stun_packet_attribute_get_xor_mapped_address(attr, &packet->header, out_ip, sizeof(out_ip), &out_port);
		fst_xcheck(ret == 0, "short IPv6 XOR-MAPPED-ADDRESS attribute is rejected");
		fst_xcheck(out_ip[0] == '\0', "output address string left empty on reject");
		fst_xcheck(out_port == 0, "output port left defined on reject");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_add_binded_address_ipv4)
	{
		/*
		 * Encode an IPv4 XOR-MAPPED-ADDRESS attribute and verify the
		 * attribute type, length, address family, and the raw 4-byte
		 * address payload at its expected offset inside the value.
		 */
		uint8_t buf[512];
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		const char *ipv4_str = "192.0.2.42";
		uint8_t expected[4];
		uint8_t *value_bytes;

		memset(buf, 0, sizeof(buf));
		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);
		fst_xcheck(inet_pton(AF_INET, ipv4_str, expected) == 1, "test IPv4 literal parses");

		switch_stun_packet_attribute_add_binded_address(packet, (char *)ipv4_str, 12345, AF_INET);

		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		fst_xcheck(ntohs(attr->type) == SWITCH_STUN_ATTR_XOR_MAPPED_ADDRESS, "attribute type is XOR_MAPPED_ADDRESS");
		fst_xcheck(ntohs(attr->length) == 8, "attribute length is 8 for IPv4");

		/* Attribute value layout: wasted(1) + family(1) + port(2) + address(4). */
		value_bytes = (uint8_t *)attr->value;
		fst_xcheck(value_bytes[1] == 1, "attribute family byte is 1 for IPv4");
		fst_xcheck(memcmp(value_bytes + 4, expected, 4) == 0, "4-byte IPv4 address written at offset 4 of attribute value");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_add_xor_binded_address_ipv4)
	{
		/*
		 * Encode then decode an IPv4 XOR-MAPPED-ADDRESS attribute and
		 * confirm the round-trip recovers the original IPv4 string —
		 * the write path must XOR the address with the magic cookie
		 * symmetrically to the read path.
		 */
		uint8_t buf[512];
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		const char *ipv4_str = "192.0.2.42";
		char out_ip[64] = { 0 };
		uint16_t out_port = 0;

		memset(buf, 0, sizeof(buf));
		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);

		switch_stun_packet_attribute_add_xor_binded_address(packet, (char *)ipv4_str, 12345, AF_INET);

		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		fst_xcheck(ntohs(attr->type) == SWITCH_STUN_ATTR_XOR_MAPPED_ADDRESS, "attribute type is XOR_MAPPED_ADDRESS");
		fst_xcheck(ntohs(attr->length) == 8, "attribute length is 8 for IPv4");

		switch_stun_packet_attribute_get_xor_mapped_address(attr, &packet->header, out_ip, sizeof(out_ip), &out_port);
		fst_check_string_equals(out_ip, ipv4_str);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_accepts_valid_hmac)
	{
		/* A packet signed with add_integrity under a given key must verify against that same key,
		   including when a leading attribute precedes MESSAGE-INTEGRITY (it is part of the HMAC input). */
		uint8_t buf[512] = { 0 };
		char software[] = "sw";
		switch_stun_packet_t *packet;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_REQUEST, NULL, buf);
		switch_stun_packet_attribute_add_software(packet, software, (uint16_t)strlen(software));
		switch_stun_packet_attribute_add_integrity(packet, "secret");
		len = (uint32_t)switch_stun_packet_length(packet);

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_SUCCESS,
				   "valid MESSAGE-INTEGRITY verifies against the signing key");
		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "wrong") == SWITCH_STATUS_FALSE,
				   "MESSAGE-INTEGRITY does not verify against a different key");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_rejects_zeroed_hmac)
	{
		/* An all-zero MESSAGE-INTEGRITY value must not verify: this is the shape a sender produces when
		   it fills the field with zeros instead of computing the HMAC. MI is the first attribute, so its
		   20-byte value sits at offset 24 (20-byte header plus 4-byte attribute header). */
		uint8_t buf[512] = { 0 };
		switch_stun_packet_t *packet;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_REQUEST, NULL, buf);
		switch_stun_packet_attribute_add_integrity(packet, "secret");
		len = (uint32_t)switch_stun_packet_length(packet);
		memset(buf + SWITCH_STUN_PACKET_MIN_LEN + 4, 0, 20);

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_FALSE,
				   "a zeroed MESSAGE-INTEGRITY value is rejected");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_trailing_fingerprint)
	{
		/* MESSAGE-INTEGRITY followed by FINGERPRINT (the layout our own responses use) must still verify:
		   the HMAC input's length field reads as if the message ended right after MESSAGE-INTEGRITY, so the
		   trailing FINGERPRINT is excluded from the computation. */
		uint8_t buf[512] = { 0 };
		switch_stun_packet_t *packet;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);
		switch_stun_packet_attribute_add_integrity(packet, "secret");
		switch_stun_packet_attribute_add_fingerprint(packet);
		len = (uint32_t)switch_stun_packet_length(packet);

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_SUCCESS,
				   "MESSAGE-INTEGRITY verifies with a trailing FINGERPRINT present");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_absent)
	{
		/* A packet with no MESSAGE-INTEGRITY attribute reports NOTFOUND, distinct from a mismatch, so the
		   caller can apply its own present-or-absent policy. */
		uint8_t buf[512] = { 0 };
		char software[] = "sw";
		switch_stun_packet_t *packet;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_REQUEST, NULL, buf);
		switch_stun_packet_attribute_add_software(packet, software, (uint16_t)strlen(software));
		len = (uint32_t)switch_stun_packet_length(packet);

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_NOTFOUND,
				   "a packet with no MESSAGE-INTEGRITY reports NOTFOUND");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_rejects_attr_after_mi)
	{
		/* Only MESSAGE-INTEGRITY-SHA256 and FINGERPRINT may follow MESSAGE-INTEGRITY. A USE-CANDIDATE
		   appended after MI leaves the HMAC prefix - and therefore the signature - valid, so it must be
		   rejected outright rather than verified and then acted on. */
		uint8_t buf[512] = { 0 };
		switch_stun_packet_t *packet;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_REQUEST, NULL, buf);
		switch_stun_packet_attribute_add_integrity(packet, "secret");
		switch_stun_packet_attribute_add_use_candidate(packet);	/* lands after MESSAGE-INTEGRITY */
		len = (uint32_t)switch_stun_packet_length(packet);

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_FALSE,
				   "a non-FINGERPRINT attribute after MESSAGE-INTEGRITY is rejected");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_oversized_attr_length)
	{
		/* An attribute length with the high bit set must not walk the cursor backward or read out of
		   bounds: the walk treats the padded length as unsigned and stops once it exceeds the bytes that
		   remain. With a leading oversized attribute, MESSAGE-INTEGRITY is never reached (NOTFOUND) and no
		   out-of-bounds access occurs (ASAN would catch a regression here). */
		uint8_t buf[64] = { 0 };
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_REQUEST, NULL, buf);
		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = htons(0x8000);
		packet->header.length = htons(4);	/* declare just the 4-byte attribute header */
		len = SWITCH_STUN_PACKET_MIN_LEN + 4;

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_NOTFOUND,
				   "an attribute length with the high bit set stops the walk without an out-of-bounds read");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_verify_integrity_allows_sha256_after_mi)
	{
		/* RFC 8489 permits MESSAGE-INTEGRITY-SHA256 to follow MESSAGE-INTEGRITY. It is inert (carries no
		   ICE state) and outside the SHA-1 HMAC's coverage, so a dual-hash sender's packet must still
		   verify on its SHA-1 MESSAGE-INTEGRITY rather than be rejected as a disallowed trailing attribute. */
		uint8_t buf[512] = { 0 };
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *sha256;
		uint32_t off;
		uint32_t len;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_REQUEST, NULL, buf);
		switch_stun_packet_attribute_add_integrity(packet, "secret");

		/* Append a MESSAGE-INTEGRITY-SHA256 attribute (32-byte value, left zero: the SHA-1 verifier does
		   not inspect it) immediately after MESSAGE-INTEGRITY. */
		off = SWITCH_STUN_PACKET_MIN_LEN + ntohs(packet->header.length);
		sha256 = (switch_stun_packet_attribute_t *)(buf + off);
		sha256->type = htons(SWITCH_STUN_ATTR_MESSAGE_INTEGRITY_SHA256);
		sha256->length = htons(32);
		packet->header.length = htons((uint16_t)(ntohs(packet->header.length) + 4 + 32));
		len = (uint32_t)switch_stun_packet_length(packet);

		fst_xcheck(switch_stun_packet_verify_integrity(buf, len, "secret") == SWITCH_STATUS_SUCCESS,
				   "a MESSAGE-INTEGRITY-SHA256 attribute after MESSAGE-INTEGRITY is tolerated");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_get_username_terminates)
	{
		/* get_username must always NUL-terminate within the caller's buffer, even when the
		   attribute value is as long as or longer than the buffer: callers use the result as a C string. */
		uint8_t abuf[128] = { 0 };
		switch_stun_packet_attribute_t *attr = (switch_stun_packet_attribute_t *)abuf;
		char dst[32];
		char *ret;
		int i;

		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = 64;	/* host order: the accessor reads attribute->length directly, as post-parse callers do */
		for (i = 0; i < 64; i++) {
			attr->value[i] = 'A';
		}

		memset(dst, 'x', sizeof(dst));
		ret = switch_stun_packet_attribute_get_username(attr, dst, sizeof(dst));
		fst_xcheck(ret == dst, "get_username returns the destination buffer");
		fst_xcheck(dst[sizeof(dst) - 1] == '\0', "over-long USERNAME is NUL-terminated at the last byte");
		fst_xcheck(strlen(dst) == sizeof(dst) - 1, "over-long USERNAME is truncated to len-1");

		attr->length = 5;
		memcpy(attr->value, "abcde", 5);
		memset(dst, 'x', sizeof(dst));
		switch_stun_packet_attribute_get_username(attr, dst, sizeof(dst));
		fst_xcheck(strlen(dst) == 5, "short USERNAME is copied and terminated at its own length");
		fst_check_string_equals(dst, "abcde");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_next_attribute_walks_whole_attributes)
	{
		/* Positive test: the iterator visits each whole attribute and stops exactly at the end of the
		   last one, including an attribute whose value ends on the buffer boundary. Guards against a
		   future change breaking normal iteration; it does not distinguish the header/TLV bounds fix
		   (a naive iterator passes it too). */
		uint8_t buf[8] = { 0 };
		switch_stun_packet_attribute_t *attr;
		void *end = buf + sizeof(buf);

		attr = (switch_stun_packet_attribute_t *)buf;
		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = 0;
		attr = (switch_stun_packet_attribute_t *)(buf + 4);
		attr->type = htons(SWITCH_STUN_ATTR_PRIORITY);
		attr->length = 0;

		attr = (switch_stun_packet_attribute_t *)buf;
		fst_xcheck(switch_stun_packet_next_attribute(attr, end) != 0, "iterator advances to the second whole attribute");
		fst_xcheck((uint8_t *)attr == buf + 4, "iterator lands exactly on the second attribute");
		fst_xcheck(switch_stun_packet_next_attribute(attr, end) == 0, "iterator stops after the last whole attribute");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_next_attribute_truncated_header)
	{
		/* After the first attribute only 2 bytes remain before end, so the next attribute's 4-byte
		   header does not fit. The iterator must confirm the header is fully in-bounds before reading
		   it and stop; reading attribute->length here would run past the buffer. The trailing bytes are
		   non-zero so the type sentinel does not stop the walk first, so the out-of-bounds read (if the
		   header check is missing) is exercised and caught under ASAN. */
		uint8_t buf[6] = { 0 };
		switch_stun_packet_attribute_t *attr = (switch_stun_packet_attribute_t *)buf;
		void *end = buf + sizeof(buf);

		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = 0;
		buf[4] = 0xff;	/* non-zero type for the truncated trailing header */
		buf[5] = 0xff;

		fst_xcheck(switch_stun_packet_next_attribute(attr, end) == 0, "iterator stops at a truncated trailing attribute header without reading past end");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_next_attribute_hbo)
	{
		/* Positive test for the _hbo iterator, which reads attribute lengths in network byte order
		   (ntohs) for callers walking raw on-the-wire packets that have not been through
		   switch_stun_packet_parse, since parse byte-swaps type and length in place: it must advance by
		   the network-order length and stop at the end. The plain macro would misread these
		   network-order lengths; this confirms the _hbo variant walks normal attributes, not a bounds
		   regression. */
		uint8_t buf[16] = { 0 };
		switch_stun_packet_attribute_t *attr;
		void *end = buf + sizeof(buf);

		attr = (switch_stun_packet_attribute_t *)buf;
		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = htons(4);	/* network order: _hbo applies ntohs, the plain macro would misread this */
		attr = (switch_stun_packet_attribute_t *)(buf + 8);
		attr->type = htons(SWITCH_STUN_ATTR_PRIORITY);
		attr->length = htons(4);

		attr = (switch_stun_packet_attribute_t *)buf;
		fst_xcheck(switch_stun_packet_next_attribute_hbo(attr, end) != 0, "hbo iterator advances to the second attribute");
		fst_xcheck((uint8_t *)attr == buf + 8, "hbo iterator lands on the second attribute using the network-order length");
		fst_xcheck(switch_stun_packet_next_attribute_hbo(attr, end) == 0, "hbo iterator stops after the last attribute");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_next_attribute_value_overruns)
	{
		/* An attribute whose 4-byte header fits before end but whose declared value extends past end
		   (more value bytes than remain) must be rejected, so the caller never reads the value out of
		   bounds. This exercises the value-length bound distinctly from a truncated header. */
		uint8_t buf[12] = { 0 };
		switch_stun_packet_attribute_t *attr;
		void *end = buf + 10;	/* ends inside the second attribute's declared value */

		attr = (switch_stun_packet_attribute_t *)buf;
		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = 0;	/* host order: empty leading attribute */
		attr = (switch_stun_packet_attribute_t *)(buf + 4);
		attr->type = htons(SWITCH_STUN_ATTR_PRIORITY);
		attr->length = 4;	/* value would occupy buf[8..11], past end (buf+10) */

		attr = (switch_stun_packet_attribute_t *)buf;
		fst_xcheck(switch_stun_packet_next_attribute(attr, end) == 0, "attribute whose value overruns end is rejected");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_walk_reaches_trailing_attribute)
	{
		/* Positive test: parse + walk over a well-formed multi-attribute packet reaches every attribute,
		   including a trailing one whose value ends on the last byte of the message. end_buf is computed
		   here rather than taken from switch_stun_lookup or handle_ice, so how those callers derive it is
		   not covered. */
		uint8_t buf[512] = { 0 };
		switch_stun_packet_t *packet;
		switch_stun_packet_attribute_t *attr;
		void *end_buf;
		int count;

		packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);

		attr = (switch_stun_packet_attribute_t *)packet->first_attribute;
		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = htons(4);
		memcpy(attr->value, "abcd", 4);

		attr = (switch_stun_packet_attribute_t *)(packet->first_attribute + 8);
		attr->type = htons(SWITCH_STUN_ATTR_USERNAME);
		attr->length = htons(4);
		memcpy(attr->value, "efgh", 4);

		packet->header.length = htons(8 + 8);

		packet = switch_stun_packet_parse(buf, SWITCH_STUN_PACKET_MIN_LEN + 8 + 8);
		fst_requires(packet != NULL);

		/* Same end_buf the iterator's callers use: the 20-byte header plus the attribute section. */
		end_buf = buf + SWITCH_STUN_PACKET_MIN_LEN + packet->header.length;

		switch_stun_packet_first_attribute(packet, attr);
		count = 1;
		while (switch_stun_packet_next_attribute(attr, end_buf)) {
			count++;
		}
		fst_xcheck(count == 2, "iterator reaches the trailing attribute in the last bytes of the message");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_integrity_key_rfc5769)
	{
		/* RFC 5769, section 2.4: a request with long-term credentials, the realm "example.org" and the password "TheMatrIX" */
		static const uint8_t request[] = {
			0x00, 0x01, 0x00, 0x60, 0x21, 0x12, 0xa4, 0x42, 0x78, 0xad, 0x34, 0x33, 0xc6, 0xad, 0x72, 0xc0,
			0x29, 0xda, 0x41, 0x2e, 0x00, 0x06, 0x00, 0x12, 0xe3, 0x83, 0x9e, 0xe3, 0x83, 0x88, 0xe3, 0x83,
			0xaa, 0xe3, 0x83, 0x83, 0xe3, 0x82, 0xaf, 0xe3, 0x82, 0xb9, 0x00, 0x00, 0x00, 0x15, 0x00, 0x1c,
			0x66, 0x2f, 0x2f, 0x34, 0x39, 0x39, 0x6b, 0x39, 0x35, 0x34, 0x64, 0x36, 0x4f, 0x4c, 0x33, 0x34,
			0x6f, 0x4c, 0x39, 0x46, 0x53, 0x54, 0x76, 0x79, 0x36, 0x34, 0x73, 0x41, 0x00, 0x14, 0x00, 0x0b,
			0x65, 0x78, 0x61, 0x6d, 0x70, 0x6c, 0x65, 0x2e, 0x6f, 0x72, 0x67, 0x00, 0x00, 0x08, 0x00, 0x14,
			0xf6, 0x70, 0x24, 0x65, 0x6d, 0xd6, 0x4a, 0x3e, 0x02, 0xb8, 0xe0, 0x71, 0x2e, 0x85, 0xc9, 0xa2,
			0x8c, 0xa8, 0x96, 0x66
		};
		static const char credentials[] = "\xe3\x83\x9e\xe3\x83\x88\xe3\x83\xaa\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xb9:example.org:TheMatrIX";
		uint8_t key[SWITCH_MD5_DIGESTSIZE];
		uint8_t buf[sizeof(request)] = { 0 };
		switch_stun_packet_t *packet = (switch_stun_packet_t *)buf;
		uint16_t unsigned_len = sizeof(request) - 24;	/* MESSAGE-INTEGRITY takes the last 24 bytes */

		switch_md5(key, credentials, strlen(credentials));
		fst_xcheck(switch_stun_packet_verify_integrity_key(request, sizeof(request), key, sizeof(key)) == SWITCH_STATUS_SUCCESS,
				   "the request verifies with its key");
		fst_xcheck(switch_stun_packet_verify_integrity_key(request, sizeof(request), key, sizeof(key) - 1) == SWITCH_STATUS_FALSE,
				   "the request does not verify with a part of the key");

		memcpy(buf, request, unsigned_len);
		packet->header.length = htons((uint16_t)(unsigned_len - SWITCH_STUN_PACKET_MIN_LEN));
		switch_stun_packet_attribute_add_integrity_key(packet, key, sizeof(key));
		fst_xcheck(!memcmp(buf, request, sizeof(request)), "signing the same request produces the same bytes");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_without_challenge)
	{
		/* A server that does not ask for credentials gets one unsigned request, even when the credentials are set */
		stun_server_t server = { 0 };
		switch_status_t status;

		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);
		fst_check_string_equals(server.ip, server.server_ip);
		fst_check(server.port != 0);
		fst_check_int_equals(server.requests, 1);
		fst_check_int_equals(server.signed_requests, 0);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_auth)
	{
		/* The second byte of the key made of "user:example.org:secret32" is zero. The nonce makes the length of
		   the request exceed 255. */
		stun_server_t server = { 0 };
		switch_status_t status;
		char nonce[301] = "";

		memset(nonce, 'n', sizeof(nonce) - 1);
		server.challenge = 1;
		server.sign = 1;
		server.nonce = nonce;
		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(server.key[1], 0);
		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);
		fst_check_string_equals(server.ip, server.server_ip);
		fst_check(server.port != 0);
		fst_check_int_equals(server.requests, 2);
		fst_check_int_equals(server.signed_requests, 1);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_auth_stale_nonce)
	{
		/* After a 438 response the request is sent again with the nonce from that response */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.sign = 1;
		server.stale = 1;
		server.nonce = "first";
		server.stale_nonce = "second";
		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);
		fst_check_string_equals(server.ip, server.server_ip);
		fst_check_int_equals(server.requests, 3);
		fst_check_int_equals(server.signed_requests, 2);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_auth_always_stale_nonce)
	{
		/* The second 438 response in a row ends the lookup */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.sign = 1;
		server.stale = 10;
		server.nonce = "first";
		server.stale_nonce = "second";
		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_FALSE);
		fst_check_string_equals(server.err, "Invalid Reply");
		fst_check_int_equals(server.requests, 3);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_auth_wrong_password)
	{
		/* Rejected credentials are not sent again */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.sign = 1;
		server.nonce = "first";
		status = stun_server_lookup(&server, "secret32", "user", "wrong", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_FALSE);
		fst_check_string_equals(server.err, "Unauthorized, username or password rejected");
		fst_check(server.ip == NULL);
		fst_check_int_equals(server.requests, 2);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_auth_no_credentials)
	{
		/* Without credentials a 401 response ends the lookup */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.sign = 1;
		server.nonce = "first";
		status = stun_server_lookup(&server, "secret32", NULL, NULL, fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_FALSE);
		fst_check_string_equals(server.err, "Unauthorized, username and password are not set");
		fst_check_int_equals(server.requests, 1);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_auth_unsigned_response)
	{
		/* A success response to a signed request has to be signed as well */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.nonce = "first";
		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_FALSE);
		fst_check_string_equals(server.err, "Invalid Message Integrity");
		fst_check(server.ip == NULL);
		fst_check_int_equals(server.requests, 2);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_parse_oversized_attribute_length)
	{
		/* A signed response with two attributes added after MESSAGE-INTEGRITY: SOFTWARE with a length that exceeds
		   the packet, and another address. The parser must reject the packet. */
		char ip[] = "192.0.2.1";
		char other_ip[] = "203.0.113.9";
		uint32_t len;

		for (len = 0xfffc; len <= 0xffff; len++) {
			uint8_t buf[512] = { 0 };
			switch_stun_packet_t *packet = switch_stun_packet_build_header(SWITCH_STUN_BINDING_RESPONSE, NULL, buf);

			switch_stun_packet_attribute_add_xor_binded_address(packet, ip, 5000, AF_INET);
			switch_stun_packet_attribute_add_integrity(packet, "secret");
			stun_server_add_attribute_header(packet, SWITCH_STUN_ATTR_SOFTWARE, (uint16_t)len);
			switch_stun_packet_attribute_add_xor_binded_address(packet, other_ip, 5000, AF_INET);

			packet = switch_stun_packet_parse(buf, (uint32_t)switch_stun_packet_length(packet));
			fst_xcheck(packet == NULL, "an attribute longer than the packet is rejected");
		}
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_oversized_realm)
	{
		/* A 401 response with REALM longer than the packet is rejected, with and without credentials */
		int len;

		for (len = 0xfffd; len <= 0xffff; len++) {
			stun_server_t server = { 0 };
			switch_status_t status;

			server.challenge = 1;
			server.nonce = "first";
			server.oversized_realm = len;
			status = stun_server_lookup(&server, "secret32", len == 0xffff ? NULL : "user", "secret32", fst_pool);

			fst_check_int_equals(status, SWITCH_STATUS_FALSE);
			fst_check_string_equals(server.err, "Invalid STUN/ICE packet");
			fst_check_int_equals(server.requests, 1);
		}
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_empty_realm)
	{
		/* An empty REALM at the end of the largest accepted response counts as no REALM */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.nonce = "first";
		server.empty_realm = 1;
		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_FALSE);
		fst_check_string_equals(server.err, "Unauthorized, no realm or nonce received");
		fst_check_int_equals(server.requests, 1);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_first_request)
	{
		/* The first request has no attributes when there are credentials and a random username otherwise */
		stun_server_t with_credentials = { 0 };
		stun_server_t without_credentials = { 0 };

		stun_server_lookup(&with_credentials, "secret32", "user", "secret32", fst_pool);
		stun_server_lookup(&without_credentials, "secret32", NULL, NULL, fst_pool);

		fst_check_int_equals(with_credentials.first_request_len, SWITCH_STUN_PACKET_MIN_LEN);
		fst_check_int_equals(without_credentials.first_request_len, SWITCH_STUN_PACKET_MIN_LEN + 4 + 32);
		fst_check_string_equals(with_credentials.ip, with_credentials.server_ip);
		fst_check_string_equals(without_credentials.ip, without_credentials.server_ip);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_truncated_response)
	{
		/* The value of the last attribute is missing */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.truncate = 4;
		status = stun_server_lookup(&server, "secret32", NULL, NULL, fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_FALSE);
		fst_check_string_equals(server.err, "Invalid STUN/ICE packet");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_lookup_duplicate_challenge)
	{
		/* The second copy of the 401 response arrives after the signed request is sent and is not taken for its reply */
		stun_server_t server = { 0 };
		switch_status_t status;

		server.challenge = 1;
		server.sign = 1;
		server.duplicate = 1;
		server.nonce = "first";
		status = stun_server_lookup(&server, "secret32", "user", "secret32", fst_pool);

		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);
		fst_check_string_equals(server.ip, server.server_ip);
		fst_check_int_equals(server.requests, 2);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_set_escaped_password)
	{
		/* The password is p"/>&32&x, the last ampersand is not escaped in the file */
		stun_server_t server = { 0 };
		switch_status_t status;
		char *value;

		server.challenge = 1;
		server.sign = 1;
		server.nonce = "first";
		status = stun_server_start(&server, "p\"/>&32&x", fst_pool);
		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);

		if (status == SWITCH_STATUS_SUCCESS) {
			stun_server_preprocess(&server, "<X-PRE-PROCESS cmd=\"stun-set\" data=\"stun_test_escaped=$${stun_test_server}\" username=\"&#117;ser\" password=\"p&quot;/&gt;&amp;32&x\"/>\n", fst_pool);
		}

		stun_server_stop(&server);

		value = switch_core_get_variable_pdup("stun_test_escaped", fst_pool);
		fst_check_string_equals(value, server.server_ip);
		fst_check_int_equals(server.requests, 2);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_set_escaped_variable)
	{
		/* The value of a variable is decoded as well, the password is ab"cd */
		stun_server_t server = { 0 };
		switch_status_t status;
		char *value;

		server.challenge = 1;
		server.sign = 1;
		server.nonce = "first";
		status = stun_server_start(&server, "ab\"cd", fst_pool);
		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);

		if (status == SWITCH_STATUS_SUCCESS) {
			switch_core_set_variable("stun_test_password", "ab&quot;cd");
			stun_server_preprocess(&server, "<X-PRE-PROCESS cmd=\"stun-set\" data=\"stun_test_decoded=$${stun_test_server}\" username=\"user\" password=\"$${stun_test_password}\"/>\n", fst_pool);
		}

		stun_server_stop(&server);

		value = switch_core_get_variable_pdup("stun_test_decoded", fst_pool);
		fst_check_string_equals(value, server.server_ip);
		fst_check_int_equals(server.requests, 2);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_set_auth)
	{
		/* username and password are taken from the stun-set line, on either side of data, and may hold variables */
		stun_server_t server = { 0 };
		switch_status_t status;
		char *text = NULL;
		char *after;
		char *before;
		char *variable;

		server.challenge = 1;
		server.sign = 1;
		server.nonce = "first";
		status = stun_server_start(&server, "secret32", fst_pool);
		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);

		if (status == SWITCH_STATUS_SUCCESS) {
			text = stun_server_preprocess(&server,
										  "<X-PRE-PROCESS cmd=\"set\" data=\"stun_test_password=secret32\"/>\n"
										  "<X-PRE-PROCESS cmd=\"stun-set\" data=\"stun_test_after=$${stun_test_server}\" username=\"user\" password=\"secret32\"/>\n"
										  "<X-PRE-PROCESS cmd=\"stun-set\" password = \"secret32\" username=\"user\" data=\"stun_test_before=$${stun_test_server}\"/>\n"
										  "<X-PRE-PROCESS cmd=\"stun-set\" data=\"stun_test_variable=$${stun_test_server}\" username=\"user\" password=\"$${stun_test_password}\"/>\n",
										  fst_pool);
		}

		stun_server_stop(&server);

		after = switch_core_get_variable_pdup("stun_test_after", fst_pool);
		before = switch_core_get_variable_pdup("stun_test_before", fst_pool);
		variable = switch_core_get_variable_pdup("stun_test_variable", fst_pool);

		fst_check_string_equals(after, server.server_ip);
		fst_check_string_equals(before, server.server_ip);
		fst_check_string_equals(variable, server.server_ip);
		fst_check_int_equals(server.requests, 6);
		fst_check_int_equals(server.signed_requests, 3);
		fst_check_string_equals(text, "<document>\n</document>\n");
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_set_no_credentials)
	{
		/* Without the attributes a server that asks for credentials leaves the variable unset */
		stun_server_t server = { 0 };
		switch_status_t status;
		char *value;

		server.challenge = 1;
		server.sign = 1;
		server.nonce = "first";
		status = stun_server_start(&server, "secret32", fst_pool);
		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);

		if (status == SWITCH_STATUS_SUCCESS) {
			stun_server_preprocess(&server, "<X-PRE-PROCESS cmd=\"stun-set\" data=\"stun_test_unset=$${stun_test_server}\"/>\n", fst_pool);
		}

		stun_server_stop(&server);

		value = switch_core_get_variable_pdup("stun_test_unset", fst_pool);
		fst_check(value == NULL);
		fst_check_int_equals(server.requests, 1);
	}
	FST_TEST_END()

	FST_TEST_BEGIN(test_stun_set_without_challenge)
	{
		/* A line with data alone works with a server that does not ask for credentials */
		stun_server_t server = { 0 };
		switch_status_t status;
		char *value;

		status = stun_server_start(&server, "secret32", fst_pool);
		fst_check_int_equals(status, SWITCH_STATUS_SUCCESS);

		if (status == SWITCH_STATUS_SUCCESS) {
			stun_server_preprocess(&server, "<X-PRE-PROCESS cmd=\"stun-set\" data=\"stun_test_open = $${stun_test_server}\"/>\n", fst_pool);
		}

		stun_server_stop(&server);

		value = switch_core_get_variable_pdup("stun_test_open", fst_pool);
		fst_check_string_equals(value, server.server_ip);
		fst_check_int_equals(server.requests, 1);
	}
	FST_TEST_END()
}
FST_SUITE_END()
}
FST_CORE_END()

