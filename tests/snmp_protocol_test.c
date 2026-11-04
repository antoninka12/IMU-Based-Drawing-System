#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "snmp_protocol.h"
#include "diagnostics.h"

/* A real SNMPv2c GET request encoded with BER, for .1.3.6.1.3.9999.1.2.0. */
static const uint8_t get_request[] = {
    0x30,0x27, 0x02,0x01,0x01, 0x04,0x06,'p','u','b','l','i','c',
    0xa0,0x1a, 0x02,0x01,0x01, 0x02,0x01,0x00, 0x02,0x01,0x00,
    0x30,0x0f, 0x30,0x0d, 0x06,0x09,
    0x2b,0x06,0x01,0x03,0xce,0x0f,0x01,0x02,0x00, 0x05,0x00
};

static bool contains(const uint8_t *data, size_t size,
                     const uint8_t *needle, size_t needle_len)
{
    for (size_t i = 0; i + needle_len <= size; ++i)
        if (!memcmp(data + i, needle, needle_len)) return true;
    return false;
}

typedef struct { const uint8_t *ptr; size_t len; } ber_slice_t;

/* Check the complete BER nesting, not just the presence of expected bytes.
 * A malformed outer/PDU length may still contain perfectly valid varbinds.
 */
static ber_slice_t read_ber_tlv(ber_slice_t *src, uint8_t expected_tag)
{
    assert(src->len >= 2 && src->ptr[0] == expected_tag);
    src->ptr++;
    src->len--;
    uint8_t first = *src->ptr++;
    src->len--;
    size_t len = first;
    if (first & 0x80) {
        unsigned octets = first & 0x7f;
        assert(octets > 0 && octets <= 2 && octets <= src->len);
        len = 0;
        while (octets--) {
            len = (len << 8) | *src->ptr++;
            src->len--;
        }
    }
    assert(len <= src->len);
    ber_slice_t value = {src->ptr, len};
    src->ptr += len;
    src->len -= len;
    return value;
}

static void assert_complete_snmp_response(const uint8_t *packet, size_t size)
{
    ber_slice_t bytes = {packet, size};
    ber_slice_t message = read_ber_tlv(&bytes, 0x30);
    assert(bytes.len == 0); /* outer SEQUENCE covers the entire UDP datagram */
    ber_slice_t version = read_ber_tlv(&message, 0x02);
    assert(version.len == 1 && version.ptr[0] == 1); /* SNMPv2c */
    ber_slice_t community = read_ber_tlv(&message, 0x04);
    assert(community.len == 6 && !memcmp(community.ptr, "public", 6));
    ber_slice_t pdu = read_ber_tlv(&message, 0xa2);
    assert(message.len == 0); /* PDU is fully inside the outer SEQUENCE */
    assert(read_ber_tlv(&pdu, 0x02).len > 0); /* request-id */
    assert(read_ber_tlv(&pdu, 0x02).len > 0); /* error-status */
    assert(read_ber_tlv(&pdu, 0x02).len > 0); /* error-index */
    ber_slice_t varbinds = read_ber_tlv(&pdu, 0x30);
    assert(pdu.len == 0); /* varbind list is fully inside the PDU */
    while (varbinds.len) {
        ber_slice_t vb = read_ber_tlv(&varbinds, 0x30);
        assert(read_ber_tlv(&vb, 0x06).len > 0); /* object identifier */
        assert(vb.len >= 2);
        uint8_t value_tag = vb.ptr[0];
        (void)read_ber_tlv(&vb, value_tag); /* value, including exceptions */
        assert(vb.len == 0);
    }
}

#define VALID_RESPONSE(reply, length) do { \
    assert((length) > 0); \
    assert_complete_snmp_response((reply), (length)); \
} while (0)

#define HAS(reply, length, ...) do { \
    const uint8_t pattern[] = { __VA_ARGS__ }; \
    assert(contains(reply, length, pattern, sizeof(pattern))); \
} while (0)

int main(void)
{
    uint8_t req[sizeof(get_request) + 1], answer[1500];
    snmp_diagnostics_t diag = { .uptime_centiseconds = 500, .imu_samples = 123,
        .i2c_errors = 4, .ble_notifications = 15, .ble_connected = true,
        .imu_sampling_rate_hz = 50 };
    memcpy(req, get_request, sizeof(get_request));
    size_t n = snmp_process_packet(req, sizeof(get_request), answer, sizeof(answer),
                                   "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0xa2); /* GetResponse-PDU */
    HAS(answer, n, 0x41,0x01,0x7b); /* Counter32 = 123 */

    assert(!snmp_process_packet(req, sizeof(get_request), answer, sizeof(answer),
                                "wrong", &diag, diagnostics_reset_statistics));
    assert(!snmp_process_packet(req, sizeof(get_request) - 1, answer, sizeof(answer),
                                "public", &diag, diagnostics_reset_statistics));

    req[13] = 0xa1; /* GETNEXT sample -> i2cErrorCount */
    n = snmp_process_packet(req, sizeof(get_request), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0x2b,0x06,0x01,0x03,0xce,0x0f,0x01,0x03,0x00);
    HAS(answer, n, 0x41,0x01,0x04);

    req[13] = 0xa0;
    req[sizeof(get_request) - 4] = 9; /* unknown object */
    n = snmp_process_packet(req, sizeof(get_request), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0x80,0x00); /* noSuchObject */

    req[13] = 0xa1;
    req[sizeof(get_request) - 4] = 7; /* beyond last object */
    n = snmp_process_packet(req, sizeof(get_request), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0x82,0x00); /* endOfMibView */

    req[13] = 0xa5; /* GETBULK, maxRepetitions=7 */
    req[23] = 7;
    req[sizeof(get_request) - 4] = 0;
    n = snmp_process_packet(req, sizeof(get_request), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    assert(n > 127); /* exercises long-form BER length encoding */
    HAS(answer, n, 0x43,0x02,0x01,0xf4); /* uptime 500 centiseconds */
    HAS(answer, n, 0x42,0x01,0x32); /* 50 Hz */

    memcpy(req, get_request, sizeof(get_request));
    req[1]++; req[13] = 0xa3; req[14]++; req[25]++; req[27]++;
    req[sizeof(get_request) - 4] = 7;
    req[sizeof(get_request) - 2] = 0x02;
    req[sizeof(get_request) - 1] = 0x01;
    req[sizeof(get_request)] = 1;
    diagnostics_imu_sample_ok();
    diagnostics_bmi160_i2c_error();
    diagnostics_ble_notification_queued();
    n = snmp_process_packet(req, sizeof(req), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0x02,0x01,0x01); /* accepted SET 1 */
    assert(diagnostics_imu_samples() == 0 && diagnostics_i2c_errors() == 0 &&
           diagnostics_ble_notifications() == 0);

    req[sizeof(req) - 1] = 2;
    n = snmp_process_packet(req, sizeof(req), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0x02,0x01,0x0a); /* wrongValue */

    req[sizeof(req) - 3] = 0x04; /* OCTET STRING instead of INTEGER */
    n = snmp_process_packet(req, sizeof(req), answer, sizeof(answer),
                            "public", &diag, diagnostics_reset_statistics);
    VALID_RESPONSE(answer, n);
    HAS(answer, n, 0x02,0x01,0x07); /* wrongType */

    puts("SNMP v2c protocol tests passed (GET/NEXT/BULK/SET/errors/community).");
    return 0;
}
