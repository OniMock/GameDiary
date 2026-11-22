/**
 * Unit tests for Nayuki QR Code generator integration
 */

#include "../framework/test_framework.h"
#include "qrcodegen/qrcodegen.h"
#include <string.h>

static void test_qr_encode_standard_url(void) {
    const char *url = "https://gamediary.onimock.com/?import=AB7X92KQ";
    uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    uint8_t temp_buf[qrcodegen_BUFFER_LEN_MAX];

    bool ok = qrcodegen_encodeText(
        url,
        temp_buf,
        qrcode,
        qrcodegen_Ecc_LOW,
        qrcodegen_VERSION_MIN,
        qrcodegen_VERSION_MAX,
        qrcodegen_Mask_AUTO,
        true
    );

    ASSERT_TRUE(ok);

    int size = qrcodegen_getSize(qrcode);
    // For a ~45 char URL, version 3 or 4 QR code: size should be 29x29 or 33x33
    ASSERT_TRUE(size >= 25 && size <= 45);

    // Module at (0, 0) is top-left corner of the finder pattern (black / true)
    ASSERT_TRUE(qrcodegen_getModule(qrcode, 0, 0));

    // Module at (size-1, 0) is top-right corner of the finder pattern (black / true)
    ASSERT_TRUE(qrcodegen_getModule(qrcode, size - 1, 0));

    // Module at (0, size-1) is bottom-left corner of finder pattern (black / true)
    ASSERT_TRUE(qrcodegen_getModule(qrcode, 0, size - 1));
}

static void test_qr_encode_empty_string(void) {
    uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    uint8_t temp_buf[qrcodegen_BUFFER_LEN_MAX];

    bool ok = qrcodegen_encodeText(
        "",
        temp_buf,
        qrcode,
        qrcodegen_Ecc_LOW,
        qrcodegen_VERSION_MIN,
        qrcodegen_VERSION_MAX,
        qrcodegen_Mask_AUTO,
        true
    );

    ASSERT_TRUE(ok);
    int size = qrcodegen_getSize(qrcode);
    ASSERT_EQ(size, 21); // Version 1 is 21x21
}

static void test_qr_encode_max_capacity_boundary(void) {
    // Attempting to encode text exceeding version 1 capacity with maxVersion=1 should return false
    char long_payload[256];
    memset(long_payload, 'A', sizeof(long_payload) - 1);
    long_payload[sizeof(long_payload) - 1] = '\0';

    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(1)];
    uint8_t temp_buf[qrcodegen_BUFFER_LEN_FOR_VERSION(1)];

    bool ok = qrcodegen_encodeText(
        long_payload,
        temp_buf,
        qrcode,
        qrcodegen_Ecc_LOW,
        1,
        1,
        qrcodegen_Mask_AUTO,
        true
    );

    ASSERT_FALSE(ok);
}

static void test_qr_encode_version_10_capacity(void) {
    char payload_150[151];
    memset(payload_150, 'B', 150);
    payload_150[150] = '\0';

    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
    uint8_t temp_buf[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];

    bool ok = qrcodegen_encodeText(
        payload_150,
        temp_buf,
        qrcode,
        qrcodegen_Ecc_LOW,
        qrcodegen_VERSION_MIN,
        10,
        qrcodegen_Mask_AUTO,
        true
    );

    ASSERT_TRUE(ok);
    int size = qrcodegen_getSize(qrcode);
    ASSERT_TRUE(size <= 57);
}

static void test_qr_encode_exceeding_version_10(void) {
    char payload_500[501];
    memset(payload_500, 'C', 500);
    payload_500[500] = '\0';

    uint8_t qrcode[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
    uint8_t temp_buf[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];

    bool ok = qrcodegen_encodeText(
        payload_500,
        temp_buf,
        qrcode,
        qrcodegen_Ecc_LOW,
        qrcodegen_VERSION_MIN,
        10,
        qrcodegen_Mask_AUTO,
        true
    );

    ASSERT_FALSE(ok);
}

void run_test_qr_code(void) {
    TEST_SUITE_BEGIN("Nayuki QR Code Generator Integration");
    TEST_RUN(test_qr_encode_standard_url);
    TEST_RUN(test_qr_encode_empty_string);
    TEST_RUN(test_qr_encode_max_capacity_boundary);
    TEST_RUN(test_qr_encode_version_10_capacity);
    TEST_RUN(test_qr_encode_exceeding_version_10);
    TEST_SUITE_END();
}
