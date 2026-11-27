#include "dailycard/common/cancel_token.hpp"
#include "dailycard/common/result.hpp"
#include "dailycard/domain/card_text_policy.hpp"
#include "infra/cpr_http_client.hpp"
#include "infra/local_secret_obfuscator.hpp"
#include "infra/spdlog_logger.hpp"
#include "infra/system_clock.hpp"
#include "infra/thread_pool_scheduler.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <gtest/gtest.h>
#include <thread>

namespace dailycard::infra::testing {

TEST(ResultAndCancelTokenTest, ValueAndErrorSemantics) {
    Result<int> okVal = 42;
    ASSERT_TRUE(okVal.has_value());
    EXPECT_EQ(*okVal, 42);

    Result<int> errVal = fail(ErrorCode::InvalidArgument, "UnitTest", "Bad arg", -1);
    ASSERT_FALSE(errVal.has_value());
    EXPECT_EQ(errVal.error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(errVal.error().component, "UnitTest");
    EXPECT_EQ(errVal.error().rawCode, -1);

    VoidResult voidOk = VoidResult::ok();
    EXPECT_TRUE(voidOk.has_value());

    VoidResult voidErr = fail(ErrorCode::Cancelled, "UnitTest", "Aborted");
    EXPECT_FALSE(voidErr.has_value());
    EXPECT_STREQ(errorCodeName(voidErr.error().code), "Cancelled");
}

TEST(ResultAndCancelTokenTest, CombinedCancelTokenPropagatesEitherSource) {
    CancelSource appCancel;
    CancelSource surfaceCancel;
    const auto combined = CancelToken::combine(appCancel.token(), surfaceCancel.token());

    EXPECT_FALSE(combined.isCancelled());
    surfaceCancel.cancel();
    EXPECT_TRUE(combined.isCancelled());
    EXPECT_FALSE(appCancel.isCancelled());
}

TEST(CardTextPolicyTest, StripsInlineMarkersAndCountsUtf8CodePoints) {
    const std::string sample = "`std::vector` 扩容需保证**强异常安全**：测试！";
    const auto visible = domain::CardTextPolicy::measureVisibleCodePoints(sample);
    ASSERT_TRUE(visible.has_value());
    // "std::vector" (11) + " " (1) + 14 Chinese/punct chars = 26
    EXPECT_EQ(*visible, 26U);

    // Invalid UTF-8 byte 0xFF must return nullopt
    const std::string badUtf8 = "bad\xFFutf8";
    EXPECT_FALSE(domain::CardTextPolicy::measureVisibleCodePoints(badUtf8).has_value());
}

TEST(SystemClockTest, FormatsUtcIso8601AndLocalCalendar) {
    SystemClock clock;
    const auto iso = clock.utcNowIso8601();
    ASSERT_EQ(iso.size(), 20U);
    EXPECT_EQ(iso[4], '-');
    EXPECT_EQ(iso[7], '-');
    EXPECT_EQ(iso[10], 'T');
    EXPECT_EQ(iso[19], 'Z');

    const auto local = clock.localNow();
    EXPECT_GE(local.year, 2024);
    EXPECT_GE(local.month, 1);
    EXPECT_LE(local.month, 12);
    EXPECT_GE(local.day, 1);
    EXPECT_LE(local.day, 31);
}

TEST(LocalSecretObfuscatorTest, RoundTripAndTamperDetection) {
    LocalSecretObfuscator obf("unit-test-salt");

    const auto emptyRes = obf.protect("");
    ASSERT_TRUE(emptyRes.has_value());
    EXPECT_TRUE(emptyRes->empty());

    const std::string secret = "sk-ant-api03-secret-token-value-12345";
    const auto enc = obf.protect(secret);
    ASSERT_TRUE(enc.has_value());
    EXPECT_NE(*enc, secret);
    EXPECT_EQ(enc->rfind("dc1:", 0), 0U);

    const auto dec = obf.unprotect(*enc);
    ASSERT_TRUE(dec.has_value());
    EXPECT_EQ(*dec, secret);

    // Flip one hex nibble to verify integrity tag rejects tampered ciphertext
    std::string tampered = *enc;
    tampered.back() = (tampered.back() == '0') ? '1' : '0';
    const auto badDec = obf.unprotect(tampered);
    EXPECT_FALSE(badDec.has_value());
    EXPECT_EQ(badDec.error().code, ErrorCode::StorageIoError);
}

TEST(ThreadPoolSchedulerTest, BackgroundAfterEveryCancelAndCleanShutdown) {
    ThreadPoolScheduler scheduler(2);

    std::promise<int> bgPromise;
    auto bgFuture = bgPromise.get_future();
    scheduler.postBackground([&bgPromise]() { bgPromise.set_value(99); });
    ASSERT_EQ(bgFuture.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_EQ(bgFuture.get(), 99);

    std::atomic<int> afterHits{0};
    scheduler.scheduleAfter(std::chrono::milliseconds(25), [&afterHits]() { ++afterHits; });

    std::atomic<int> periodicHits{0};
    const auto timerId = scheduler.scheduleEvery(
        std::chrono::milliseconds(20), [&periodicHits]() { ++periodicHits; });

    std::this_thread::sleep_for(std::chrono::milliseconds(90));
    scheduler.cancelTimer(timerId);
    const int snapshotAfterCancel = periodicHits.load();
    EXPECT_EQ(afterHits.load(), 1);
    EXPECT_GE(snapshotAfterCancel, 2);

    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    EXPECT_LE(periodicHits.load(), snapshotAfterCancel + 1);

    scheduler.shutdown();
}

TEST(CprHttpClientTest, ValidatesArgumentsAndRespectsPreCancelledToken) {
    CprHttpClient client;
    CancelToken uncancelled;

    pal::HttpRequest badScheme;
    badScheme.url = "ftp://example.com/file";
    auto r1 = client.execute(badScheme, uncancelled);
    ASSERT_FALSE(r1.has_value());
    EXPECT_EQ(r1.error().code, ErrorCode::InvalidArgument);

    pal::HttpRequest badMethod;
    badMethod.url = "https://example.com";
    badMethod.method = "DELETE";
    auto r2 = client.execute(badMethod, uncancelled);
    ASSERT_FALSE(r2.has_value());
    EXPECT_EQ(r2.error().code, ErrorCode::InvalidArgument);

    CancelSource cs;
    cs.cancel();
    pal::HttpRequest validReq;
    validReq.url = "https://example.com";
    auto r3 = client.execute(validReq, cs.token());
    ASSERT_FALSE(r3.has_value());
    EXPECT_EQ(r3.error().code, ErrorCode::Cancelled);
}

TEST(SpdlogLoggerTest, WritesRotatingLogWithoutThrowing) {
    const auto tmpDir =
        std::filesystem::temp_directory_path() / "dailycard_infra_logger_test";
    std::filesystem::remove_all(tmpDir);

    {
        SpdlogLogger logger(tmpDir, false);
        logger.log(pal::LogLevel::Info, "InfraTest", "Logger smoke message");
        logger.log(pal::LogLevel::Error, "InfraTest", "Error smoke message");
    }

    EXPECT_TRUE(std::filesystem::exists(tmpDir / "logs" / "dailycard.log"));
    std::filesystem::remove_all(tmpDir);
}

} // namespace dailycard::infra::testing
