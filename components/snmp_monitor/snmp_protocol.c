#include "snmp_protocol.h"

#include <string.h>

/* Experimental MIB branch, for private lab use only; NOT an allocated PEN.
 * All seven scalar objects have an instance suffix .0. Change the root here.
 */
static const uint32_t oid_root[] = {1, 3, 6, 1, 3, 9999, 1};

enum { MAX_ARCS = 16, MAX_REQUESTS = 8, MAX_RESULTS = 32 };
enum { GET = 0xa0, GETNEXT = 0xa1, RESPONSE = 0xa2,
       SET = 0xa3, GETBULK = 0xa5 };

typedef struct { const uint8_t *ptr; size_t len; } slice_t;
typedef struct { uint8_t *buffer; size_t capacity, used; } writer_t;

typedef struct {
    uint32_t oid[MAX_ARCS];
    size_t oid_len;
    uint8_t tag;
    uint32_t value;
} binding_t;

static bool read_tlv(slice_t *src, uint8_t *tag, slice_t *value)
{
    if (src->len < 2) return false;
    *tag = *src->ptr++;
    src->len--;
    uint8_t first = *src->ptr++;
    src->len--;
    size_t length = first;
    if (first & 0x80) {
        unsigned octets = first & 0x7f;
        if (octets == 0 || octets > 2 || octets > src->len) return false;
        length = 0;
        while (octets--) {
            length = (length << 8) | *src->ptr++;
            src->len--;
        }
    }
    if (length > src->len) return false;
    *value = (slice_t){src->ptr, length};
    src->ptr += length;
    src->len -= length;
    return true;
}

static bool read_integer(slice_t encoded, int32_t *result)
{
    if (encoded.len < 1 || encoded.len > 4) return false;
    int64_t n = (int8_t)encoded.ptr[0];
    for (size_t i = 1; i < encoded.len; ++i)
        n = n * 256 + encoded.ptr[i];
    *result = (int32_t)n;
    return true;
}

static bool read_subid(slice_t *data, uint32_t *subid)
{
    uint32_t n = 0;
    for (size_t i = 0; i < 5 && data->len; ++i) {
        uint8_t c = *data->ptr++;
        data->len--;
        if (n > (UINT32_MAX >> 7)) return false;
        n = (n << 7) | (c & 0x7f);
        if (!(c & 0x80)) {
            *subid = n;
            return true;
        }
    }
    return false;
}

static bool read_oid(slice_t data, binding_t *binding)
{
    uint32_t first;
    if (!read_subid(&data, &first)) return false;
    binding->oid[0] = first < 40 ? 0 : first < 80 ? 1 : 2;
    binding->oid[1] = first - binding->oid[0] * 40;
    binding->oid_len = 2;
    while (data.len) {
        if (binding->oid_len == MAX_ARCS ||
            !read_subid(&data, &binding->oid[binding->oid_len])) return false;
        binding->oid_len++;
    }
    return true;
}

static int compare_oid(const binding_t *a, const binding_t *b)
{
    size_t count = a->oid_len < b->oid_len ? a->oid_len : b->oid_len;
    for (size_t i = 0; i < count; ++i) {
        if (a->oid[i] < b->oid[i]) return -1;
        if (a->oid[i] > b->oid[i]) return 1;
    }
    return (a->oid_len > b->oid_len) - (a->oid_len < b->oid_len);
}

static binding_t object_oid(unsigned index)
{
    binding_t result = {0};
    result.oid_len = sizeof(oid_root) / sizeof(oid_root[0]) + 2;
    memcpy(result.oid, oid_root, sizeof(oid_root));
    result.oid[result.oid_len - 2] = index;
    result.oid[result.oid_len - 1] = 0;
    return result;
}

static unsigned find_object(const binding_t *requested, bool next)
{
    for (unsigned index = 1; index <= 7; ++index) {
        binding_t candidate = object_oid(index);
        int comparison = compare_oid(&candidate, requested);
        if (next ? comparison > 0 : comparison == 0) return index;
    }
    return 0;
}

static binding_t get_object(binding_t requested, bool next,
                            const snmp_diagnostics_t *diag)
{
    unsigned index = find_object(&requested, next);
    if (!index) {
        requested.tag = next ? 0x82 : 0x80; /* endOfMibView / noSuchObject */
        return requested;
    }
    binding_t out = object_oid(index);
    switch (index) {
        case 1: out.tag = 0x43; out.value = diag->uptime_centiseconds; break;
        case 2: out.tag = 0x41; out.value = diag->imu_samples; break;
        case 3: out.tag = 0x41; out.value = diag->i2c_errors; break;
        case 4: out.tag = 0x41; out.value = diag->ble_notifications; break;
        case 5: out.tag = 0x02; out.value = diag->ble_connected ? 1 : 0; break;
        case 6: out.tag = 0x42; out.value = diag->imu_sampling_rate_hz; break;
        default: out.tag = 0x02; out.value = 0; break; /* resetStatistics GET */
    }
    return out;
}

static bool put(writer_t *w, const uint8_t *data, size_t len)
{
    if (len > w->capacity - w->used) return false;
    w->used += len;
    memcpy(w->buffer + w->capacity - w->used, data, len);
    return true;
}

static bool header(writer_t *w, uint8_t tag, size_t length)
{
    uint8_t h[4] = {tag, 0, 0, 0};
    size_t size = 2;
    if (length < 128) h[1] = (uint8_t)length;
    else if (length <= 255) { h[1] = 0x81; h[2] = (uint8_t)length; size = 3; }
    else if (length <= 65535) {
        h[1] = 0x82; h[2] = (uint8_t)(length >> 8);
        h[3] = (uint8_t)length; size = 4;
    } else return false;
    return put(w, h, size);
}

static bool integer_tlv(writer_t *w, uint8_t tag, uint32_t number)
{
    uint8_t bytes[5];
    size_t len = 0;
    do {
        bytes[4 - len++] = (uint8_t)number;
        number >>= 8;
    } while (number);
    if (bytes[5 - len] & 0x80) bytes[4 - len++] = 0;
    return put(w, bytes + 5 - len, len) && header(w, tag, len);
}

static bool signed_integer_tlv(writer_t *w, int32_t number)
{
    uint8_t bytes[4];
    uint32_t u = (uint32_t)number;
    for (int i = 3; i >= 0; --i) { bytes[i] = (uint8_t)u; u >>= 8; }
    size_t start = 0;
    while (start < 3 &&
           ((bytes[start] == 0 && !(bytes[start + 1] & 0x80)) ||
            (bytes[start] == 0xff && (bytes[start + 1] & 0x80)))) start++;
    return put(w, bytes + start, 4 - start) && header(w, 0x02, 4 - start);
}

static bool write_subid(uint32_t n, uint8_t *bytes, size_t *length)
{
    uint8_t reverse[5];
    size_t count = 0;
    do { reverse[count++] = (uint8_t)(n & 0x7f); n >>= 7; } while (n);
    for (size_t i = 0; i < count; ++i)
        bytes[i] = reverse[count - 1 - i] | (i + 1 < count ? 0x80 : 0);
    *length = count;
    return true;
}

static bool oid_tlv(writer_t *w, const binding_t *binding)
{
    uint8_t buf[MAX_ARCS * 5];
    size_t used = 0, length = 0;
    if (binding->oid_len < 2 || binding->oid[0] > 2 ||
        (binding->oid[0] < 2 && binding->oid[1] > 39)) return false;
    write_subid(binding->oid[0] * 40 + binding->oid[1], buf, &length);
    used += length;
    for (size_t i = 2; i < binding->oid_len; ++i) {
        write_subid(binding->oid[i], buf + used, &length);
        used += length;
    }
    return put(w, buf, used) && header(w, 0x06, used);
}

static bool write_binding(writer_t *w, const binding_t *binding)
{
    size_t start = w->used;
    if (binding->tag == 0x80 || binding->tag == 0x82 || binding->tag == 0x05) {
        if (!header(w, binding->tag, 0)) return false;
    } else if (binding->tag == 0x02) {
        if (!signed_integer_tlv(w, (int32_t)binding->value)) return false;
    } else if (!integer_tlv(w, binding->tag, binding->value)) return false;
    return oid_tlv(w, binding) && header(w, 0x30, w->used - start);
}

size_t snmp_process_packet(const uint8_t *packet, size_t packet_len,
                           uint8_t *reply, size_t reply_capacity,
                           const char *community,
                           const snmp_diagnostics_t *diag,
                           void (*reset_statistics)(void))
{
    if (!packet || !reply || !community || !diag || !reset_statistics) return 0;
    slice_t src = {packet, packet_len}, message, version, comm, pdu, field;
    uint8_t tag;
    int32_t version_number, request_id, field1, field2;
    if (!read_tlv(&src, &tag, &message) || tag != 0x30 || src.len ||
        !read_tlv(&message, &tag, &version) || tag != 0x02 ||
        !read_integer(version, &version_number) || version_number != 1 ||
        !read_tlv(&message, &tag, &comm) || tag != 0x04 ||
        comm.len != strlen(community) || memcmp(comm.ptr, community, comm.len) ||
        !read_tlv(&message, &tag, &pdu) || message.len ||
        (tag != GET && tag != GETNEXT && tag != SET && tag != GETBULK)) return 0;
    uint8_t operation = tag;
    if (!read_tlv(&pdu, &tag, &field) || tag != 0x02 ||
        !read_integer(field, &request_id) ||
        !read_tlv(&pdu, &tag, &field) || tag != 0x02 ||
        !read_integer(field, &field1) ||
        !read_tlv(&pdu, &tag, &field) || tag != 0x02 ||
        !read_integer(field, &field2) ||
        !read_tlv(&pdu, &tag, &field) || tag != 0x30 || pdu.len) return 0;

    binding_t requests[MAX_REQUESTS] = {0};
    size_t count = 0;
    while (field.len) {
        slice_t vb, encoded_oid, value;
        if (count == MAX_REQUESTS ||
            !read_tlv(&field, &tag, &vb) || tag != 0x30 ||
            !read_tlv(&vb, &tag, &encoded_oid) || tag != 0x06 ||
            !read_oid(encoded_oid, &requests[count]) ||
            !read_tlv(&vb, &tag, &value) || vb.len) return 0;
        requests[count].tag = tag;
        if (operation == SET && tag == 0x02) {
            int32_t number;
            if (!read_integer(value, &number)) return 0;
            requests[count].value = (uint32_t)number;
        }
        ++count;
    }

    binding_t results[MAX_RESULTS] = {0};
    size_t result_count = 0;
    int32_t error_status = 0, error_index = 0;
    bool reset = false;
    if (operation == SET) {
        for (size_t i = 0; i < count; ++i) {
            unsigned index = find_object(&requests[i], false);
            if (index != 7 || count != 1) {
                error_status = index ? 17 : 11; /* notWritable / noCreation */
            } else if (requests[i].tag != 0x02) {
                error_status = 7; /* wrongType */
            } else if (requests[i].value != 1) {
                error_status = 10; /* wrongValue */
            } else reset = true;
            if (error_status) { error_index = (int32_t)i + 1; break; }
        }
        if (!error_status && count == 1) {
            results[0] = object_oid(7);
            results[0].tag = 0x02;
            results[0].value = 1; /* echo the accepted SET value */
        } else memcpy(results, requests, count * sizeof(binding_t));
        result_count = count;
    } else if (operation == GETBULK) {
        if (field1 < 0 || field2 < 0) return 0;
        size_t nonrepeaters = (size_t)field1 < count ? (size_t)field1 : count;
        for (size_t i = 0; i < nonrepeaters; ++i)
            results[result_count++] = get_object(requests[i], true, diag);
        size_t repetitions = (size_t)field2 < 10 ? (size_t)field2 : 10;
        for (size_t rep = 0; rep < repetitions; ++rep) {
            for (size_t i = nonrepeaters; i < count; ++i) {
                if (result_count == MAX_RESULTS) break;
                requests[i] = get_object(requests[i], true, diag);
                results[result_count++] = requests[i];
            }
        }
    } else {
        for (size_t i = 0; i < count; ++i)
            results[result_count++] = get_object(requests[i], operation == GETNEXT, diag);
    }

    writer_t w = {reply, reply_capacity, 0};
    size_t start = w.used;
    for (size_t i = result_count; i > 0; --i)
        if (!write_binding(&w, &results[i - 1])) return 0;
    if (!header(&w, 0x30, w.used - start)) return 0;
    start = w.used;
    if (!signed_integer_tlv(&w, error_index) ||
        !signed_integer_tlv(&w, error_status) ||
        !signed_integer_tlv(&w, request_id) ||
        !header(&w, RESPONSE, w.used - start)) return 0;
    start = w.used;
    if (!put(&w, comm.ptr, comm.len) || !header(&w, 0x04, comm.len) ||
        !signed_integer_tlv(&w, 1) ||
        !header(&w, 0x30, w.used - start)) return 0;
    memmove(reply, reply + reply_capacity - w.used, w.used);
    if (reset && !error_status) reset_statistics();
    return w.used;
}
