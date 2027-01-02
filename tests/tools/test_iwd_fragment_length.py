"""Check the iwd 3.12 EAP-TLS fragment length backport (CVE-2026-156847).

eap_tls_handle_fragmented_request() subtracted the 4-byte TLS Message Length
field whenever the L flag was set, but eap_tls_init_request_assembly() skips
its length check when a reassembly buffer already exists.  A later fragment
shorter than 4 bytes then underflowed len, defeated the capacity check and
reached databuf_append() with a huge length.

This test applies the package patch to the affected iwd 3.12 source excerpt,
compiles it with minimal ELL stubs, and probes crafted fragmented requests.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PATCH = TOP / "packages/iwd/eap-tls-fragment-length.patch"

IWD_SOURCE = r'''/*
 *
 *  Wireless daemon for Linux
 *
 *  Copyright (C) 2018-2019  Intel Corporation. All rights reserved.
 *
 *  This library is free software; you can redistribute it and/or
 *  modify it under the terms of the GNU Lesser General Public
 *  License as published by the Free Software Foundation; either
 *  version 2.1 of the License, or (at your option) any later version.
 *
 *  This library is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 *  Lesser General Public License for more details.
 *
 *  You should have received a copy of the GNU Lesser General Public
 *  License along with this library; if not, write to the Free Software
 *  Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 *
 */
struct databuf {
	uint8_t *data;
	size_t len;
	size_t capacity;
};

static struct databuf *databuf_new(size_t capacity)
{
	struct databuf *databuf;

	if (!capacity)
		return NULL;

	databuf = l_new(struct databuf, 1);
	databuf->data = l_malloc(capacity);
	databuf->capacity = capacity;

	return databuf;
}

static void databuf_append(struct databuf *databuf, const uint8_t *data,
								size_t data_len)
{
	size_t new_len;

	if (!databuf)
		return;

	new_len = databuf->len + data_len;

	if (new_len > databuf->capacity) {
		databuf->capacity = new_len * 2;
		databuf->data = l_realloc(databuf->data, databuf->capacity);
	}

	memcpy(databuf->data + databuf->len, data, data_len);

	databuf->len = new_len;
}

static void databuf_free(struct databuf *databuf)
{
	if (!databuf)
		return;

	l_free(databuf->data);
	l_free(databuf);
}

#define EAP_TLS_PDU_MAX_LEN 65536

#define EAP_TLS_HEADER_LEN  6

#define EAP_TLS_HEADER_OCTET_FLAGS 5
#define EAP_TLS_HEADER_OCTET_FRAG_LEN 6

enum eap_tls_flag {
	/* Reserved    = 0x00, */
	EAP_TLS_FLAG_S    = 0x20,
	EAP_TLS_FLAG_M    = 0x40,
	EAP_TLS_FLAG_L    = 0x80,
};

struct eap_tls_state {
	enum eap_tls_version version_negotiated;

	struct l_tls *tunnel;

	bool method_completed:1;
	bool phase2_failed:1;

	struct databuf *plain_buf;
	struct databuf *tx_pdu_buf;
	struct databuf *rx_pdu_buf;

	size_t tx_frag_offset;
	size_t tx_frag_last_len;

	bool expecting_frag_ack:1;
	bool tunnel_ready:1;
	bool tls_session_resumed:1;
	bool tls_cache_disabled:1;

	struct l_queue *ca_cert;
	struct l_certchain *client_cert;
	struct l_key *client_key;
	char **domain_mask;

	const struct eap_tls_variant_ops *variant_ops;
	void *variant_data;
};
static int eap_tls_init_request_assembly(struct eap_state *eap,
						const uint8_t *pkt, size_t len,
						uint8_t flags)
{
	struct eap_tls_state *eap_tls = eap_get_data(eap);
	size_t tls_msg_len;

	if (eap_tls->rx_pdu_buf) {
		/*
		 * EAP-TLS: RFC 5216 Section 3.1
		 *
		 * The L bit (length included) is set to indicate the presence
		 * of the four-octet TLS Message Length field, and MUST be set
		 * for the first fragment of a fragmented TLS message or set of
		 * messages.
		 */
		l_debug("%s: Server has set the L bit in the fragment other "
			"than the first of a fragmented TLS message.",
						eap_get_method_name(eap));

		return 0;
	}

	if (len < 4)
		return -EINVAL;

	tls_msg_len = l_get_be32(pkt);
	len -= 4;

	if (tls_msg_len > EAP_TLS_PDU_MAX_LEN) {
		l_warn("%s: Fragmented pkt size is larger than %u.",
				eap_get_method_name(eap), EAP_TLS_PDU_MAX_LEN);

		return -EINVAL;
	}

	if (tls_msg_len == len) {
		/*
		 * EAP-TLS: RFC 5216 Section 3.1
		 *
		 * The L bit (length included) is set to indicate the presence
		 * of the four-octet TLS Message Length field, and MUST be set
		 * for the first fragment of a fragmented TLS message or set of
		 * messages.
		 *
		 * EAP-TTLSv0: RFC 5281, Section 9.2.2:
		 * "Unfragmented messages MAY have the L bit set and include
		 * the length of the message (though this information is
		 * redundant)."
		 *
		 * Some of the PEAP server implementations set the L flag along
		 * with redundant TLS Message Length field for the un-fragmented
		 * packets.
		 */
		l_debug("%s: Server has set the redundant TLS Message Length "
					"field for the un-fragmented packet.",
						eap_get_method_name(eap));

		return -ENOMSG;
	}

	if (tls_msg_len < len) {
		l_warn("%s: Fragmented pkt size is smaller than the received "
					"packet.", eap_get_method_name(eap));

		return -EINVAL;
	}

	eap_tls->rx_pdu_buf = databuf_new(tls_msg_len);

	if (!(flags & EAP_TLS_FLAG_M)) {
		/*
		 * EAP-TLS: RFC 5216 Section 3.1
		 *
		 * The M bit (more fragments) is set on all but the last
		 * fragment.
		 *
		 * Note: Some of the EAP-TLS based server implementations break
		 * the protocol and do not set the M flag for the first packet
		 * during the fragmented transmission. To stay compatible with
		 * such devices, we have relaxed this requirement.
		 */
		l_debug("%s: Server has failed to set the M flag in the first"
				" packet of the fragmented transmission.",
						eap_get_method_name(eap));

		return -EAGAIN;
	}

	return 0;
}

static int eap_tls_handle_fragmented_request(struct eap_state *eap,
						const uint8_t *pkt,
						size_t len,
						uint8_t flags_version)
{
	struct eap_tls_state *eap_tls = eap_get_data(eap);
	int r = 0;

	if (flags_version & EAP_TLS_FLAG_L) {
		r = eap_tls_init_request_assembly(eap, pkt, len, flags_version);
		if (r && r != -EAGAIN)
			return r;

		pkt += 4;
		len -= 4;
	}

	if (!eap_tls->rx_pdu_buf)
		return -EINVAL;

	if (eap_tls->rx_pdu_buf->capacity < eap_tls->rx_pdu_buf->len + len) {
		l_error("%s: Request fragment pkt size mismatch.",
						eap_get_method_name(eap));
		return -EINVAL;
	}

	databuf_append(eap_tls->rx_pdu_buf, pkt, len);

	if (flags_version & EAP_TLS_FLAG_M)
		return -EAGAIN;

	return r;
}
'''

HARNESS = r'''/*
 * Exercise the patched iwd 3.12 EAP-TLS fragment reassembly with minimal
 * stubs for ELL and the rest of eap-tls-common.c.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct eap_state {
	void *data;
};

enum eap_tls_version {
	EAP_TLS_VERSION_0 = 0,
	EAP_TLS_VERSION_1 = 1,
};

struct l_tls;
struct l_queue;
struct l_certchain;
struct l_key;
struct l_settings;
struct eap_tls_variant_ops;

static unsigned int malloc_calls;
static unsigned int realloc_calls;
static unsigned int memcpy_calls;

static void *track_malloc(size_t size)
{
	malloc_calls++;
	return malloc(size);
}

static void *track_realloc(void *ptr, size_t size)
{
	realloc_calls++;
	return realloc(ptr, size);
}

static void *eap_get_data(struct eap_state *eap)
{
	return eap->data;
}

static const char *eap_get_method_name(struct eap_state *eap)
{
	(void)eap;
	return "EAP-TLS";
}

static uint32_t get_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
		((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

#define l_new(type, count) ((type *)calloc((count), sizeof(type)))
#define l_malloc(size) track_malloc(size)
#define l_realloc(ptr, size) track_realloc((ptr), (size))
#define l_free(ptr) free(ptr)
#define l_get_be32(ptr) get_be32(ptr)
static void test_log(const char *fmt, ...)
{
	(void)fmt;
}

#define l_debug(...) test_log(__VA_ARGS__)
#define l_warn(...) test_log(__VA_ARGS__)
#define l_error(...) test_log(__VA_ARGS__)
#define memcpy(dst, src, len) \
	(memcpy_calls++, memcpy((dst), (src), (len)))

#include "src/eap-tls-common.c"

#undef memcpy

static struct eap_tls_state tls;
static struct eap_state eap = { .data = &tls };

static int send_first_fragment(void)
{
	uint8_t pkt[14] = { 0, 0, 0, 100 };
	int rc;

	memset(pkt + 4, 'A', 10);
	rc = eap_tls_handle_fragmented_request(&eap, pkt, sizeof(pkt),
				EAP_TLS_FLAG_L | EAP_TLS_FLAG_M |
				EAP_TLS_VERSION_1);
	if (rc != -EAGAIN)
		return 1;
	if (!tls.rx_pdu_buf || tls.rx_pdu_buf->len != 10 ||
			tls.rx_pdu_buf->capacity != 100)
		return 2;
	return 0;
}

static void snapshot(unsigned int *mc, unsigned int *rc)
{
	*mc = memcpy_calls;
	*rc = realloc_calls;
}

int main(int argc, char **argv)
{
	unsigned int base_memcpy, base_realloc;
	size_t len = 0;
	int rc;

	if (argc < 2)
		return 2;
	if (send_first_fragment())
		return 3;

	if (strcmp(argv[1], "short-l") == 0) {
		uint8_t pkt[4] = { 0 };

		if (argc != 3)
			return 2;
		len = strtoull(argv[2], NULL, 10);
		if (len > sizeof(pkt))
			return 2;
		snapshot(&base_memcpy, &base_realloc);
		rc = eap_tls_handle_fragmented_request(&eap, pkt, len,
					EAP_TLS_FLAG_L | EAP_TLS_VERSION_1);
	} else if (strcmp(argv[1], "overflow-arithmetic") == 0) {
		uint8_t pkt[4] = { 0 };

		len = SIZE_MAX - 5;
		snapshot(&base_memcpy, &base_realloc);
		rc = eap_tls_handle_fragmented_request(&eap, pkt, len,
					EAP_TLS_VERSION_1);
	} else if (strcmp(argv[1], "overflow-capacity") == 0) {
		uint8_t pkt[4 + 91] = { 0, 0, 0, 100 };

		len = sizeof(pkt);
		snapshot(&base_memcpy, &base_realloc);
		rc = eap_tls_handle_fragmented_request(&eap, pkt, len,
					EAP_TLS_FLAG_L | EAP_TLS_VERSION_1);
	} else if (strcmp(argv[1], "valid-final") == 0) {
		uint8_t pkt[4 + 90] = { 0, 0, 0, 100 };

		memset(pkt + 4, 'B', 90);
		len = sizeof(pkt);
		snapshot(&base_memcpy, &base_realloc);
		rc = eap_tls_handle_fragmented_request(&eap, pkt, len,
					EAP_TLS_FLAG_L | EAP_TLS_VERSION_1);
	} else {
		return 2;
	}

	printf("rc=%d len=%zu appended=%u realloc=%u buf_len=%zu capacity=%zu\n",
		rc, len, memcpy_calls - base_memcpy,
		realloc_calls - base_realloc, tls.rx_pdu_buf->len,
		tls.rx_pdu_buf->capacity);
	databuf_free(tls.rx_pdu_buf);
	return 0;
}
'''


@unittest.skipUnless(shutil.which("patch") and shutil.which(os.environ.get("CC", "cc")),
                     "needs patch and a C compiler")
class IwdFragmentLength(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-iwd-fragment.")
        cls.addClassCleanup(cls.tmp.cleanup)
        root = Path(cls.tmp.name)
        source = root / "src/eap-tls-common.c"
        source.parent.mkdir(parents=True)
        source.write_text(IWD_SOURCE)
        result = subprocess.run(["patch", "-p1", "-N", "-i", str(PATCH)],
                                cwd=root, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(f"package patch does not apply:\n{result.stdout}{result.stderr}")
        (root / "harness.c").write_text(HARNESS)
        cls.binary = root / "harness"
        cc = os.environ.get("CC", "cc")
        result = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                                 "-o", str(cls.binary), str(root / "harness.c")],
                                capture_output=True, text=True, timeout=60)
        if result.returncode:
            raise AssertionError(f"cannot compile EAP-TLS fixture:\n{result.stderr}")

    def probe(self, *args):
        result = subprocess.run([str(self.binary), *args], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        fields = dict(item.split("=", 1) for item in result.stdout.split())
        return fields

    def assert_rejected_before_append(self, fields):
        self.assertEqual(fields["rc"], "-22")
        self.assertEqual(fields["appended"], "0")
        self.assertEqual(fields["realloc"], "0")
        self.assertEqual(fields["buf_len"], "10")
        self.assertEqual(fields["capacity"], "100")

    def test_short_l_fragments_are_rejected_before_append(self):
        for length in range(4):
            with self.subTest(length=length):
                self.assert_rejected_before_append(self.probe("short-l", str(length)))

    def test_overflowing_fragment_lengths_are_rejected_before_append(self):
        # A length whose addition to buf->len wraps size_t, and a normal
        # length that is larger than the remaining capacity.
        for mode in ("overflow-arithmetic", "overflow-capacity"):
            with self.subTest(mode=mode):
                self.assert_rejected_before_append(self.probe(mode))

    def test_fragment_that_fits_is_still_appended(self):
        fields = self.probe("valid-final")
        self.assertEqual(fields["rc"], "0")
        self.assertEqual(fields["appended"], "1")
        self.assertEqual(fields["realloc"], "0")
        self.assertEqual(fields["buf_len"], "100")
        self.assertEqual(fields["capacity"], "100")


if __name__ == "__main__":
    unittest.main()
