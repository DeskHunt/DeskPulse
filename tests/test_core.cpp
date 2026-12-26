// DeskPulse core unit tests (no network, no UI, deterministic).
// Covers the pure parts of V.1.1/1.1.1: scene registry, monitor selection
// policy (stable id / fallback), SRM policy/scheduler, battery alerts, updater
// version/JSON/URL/SHA/PE policy and monthly schedule rules.

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#include "battery_alert.h"
#include "battery_core.h"
#include "bluetooth_battery_status.h"
#include "monitor_layout.h"
#include "scene_registry.h"
#include "srm.h"
#include "updater_core.h"
#include "watch_clock_style.h"
#include "watch_mechanism.h"
#include "calendar_weather_mode.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void CheckImpl(bool ok, const char* expr, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, expr);
    }
}
#define CHECK(expr) CheckImpl((expr), #expr, __LINE__)

using namespace DeskPulse;

void TestVersions() {
    UpdaterCore::Version a, b;
    CHECK(UpdaterCore::ParseStrictVersion("v1.1.0", &a));
    CHECK(a.major == 1 && a.minor == 1 && a.patch == 0);
    CHECK(UpdaterCore::ParseStrictVersion("v1.0.10", &b));
    CHECK(UpdaterCore::ParseStrictVersion("v1.0.9", &a));
    CHECK(UpdaterCore::CompareVersions(a, b) < 0);            // 1.0.9 < 1.0.10 (numeric, not lexicographic)
    CHECK(UpdaterCore::ParseStrictVersion("v1.1.0", &a));
    CHECK(UpdaterCore::ParseStrictVersion("v1.0.9", &b));
    CHECK(UpdaterCore::CompareVersions(a, b) > 0);            // 1.1.0 > 1.0.9
    CHECK(UpdaterCore::CompareVersions(a, a) == 0);           // equal versions
    CHECK(UpdaterCore::IsNewerVersion(a, b));
    CHECK(!UpdaterCore::IsNewerVersion(a, a));                // never offer the same version
    CHECK(!UpdaterCore::ParseStrictVersion("v1.2.0-beta", &a));  // pre-release rejected
    CHECK(!UpdaterCore::ParseStrictVersion("v1.2.0+build", &a));
    CHECK(!UpdaterCore::ParseStrictVersion("1.2.0", &a));     // missing v
    CHECK(!UpdaterCore::ParseStrictVersion("v01.2.3", &a));   // leading zero
    CHECK(!UpdaterCore::ParseStrictVersion("v1.2", &a));
    CHECK(!UpdaterCore::ParseStrictVersion("v1.2.3.4", &a));
    CHECK(!UpdaterCore::ParseStrictVersion("V1.2.3", &a));
    CHECK(UpdaterCore::ParseStrictVersion("v1.0.0", &a));
    CHECK(UpdaterCore::ParseStrictVersion("v10.20.30", &b));
    CHECK(UpdaterCore::CompareVersions(a, b) < 0);
    CHECK(UpdaterCore::ParseVersionNumbers("1.1.0", &a));
    CHECK(UpdaterCore::VersionToString(a) == "1.1.0");
    // Updater 1.1.4 helpers: numeric version argument, Downloads file name,
    // and readiness-signal requirement for builds from 1.1.4 onward.
    CHECK(UpdaterCore::VersionNumberFromTag("v1.1.4") == "1.1.4");
    CHECK(UpdaterCore::VersionNumberFromTag("1.1.4").empty());
    CHECK(UpdaterCore::VersionNumberFromTag("v1.1.4-beta").empty());
    CHECK(UpdaterCore::UpdateDownloadFileName("v1.1.4") == "DeskPulse-1.1.4.exe");
    CHECK(UpdaterCore::UpdateDownloadFileName("v1.1.3") == "DeskPulse-1.1.3.exe");
    CHECK(UpdaterCore::UpdateDownloadFileName("1.1.4").empty());
    CHECK(!UpdaterCore::RequiresUpdateReadySignal(UpdaterCore::Version{1, 1, 3}));
    CHECK(UpdaterCore::RequiresUpdateReadySignal(UpdaterCore::Version{1, 1, 4}));
    CHECK(UpdaterCore::RequiresUpdateReadySignal(UpdaterCore::Version{1, 2, 0}));
}

void TestReleases() {
    const std::string json = R"JSON([
      {"tag_name":"v1.2.0-beta","name":"Beta","draft":false,"prerelease":true,"published_at":"2026-12-01T10:00:00Z","body":"beta notes","assets":[]},
      {"tag_name":"v1.1.0","name":"DeskPulse V.1.1","draft":false,"prerelease":false,"published_at":"2026-12-20T10:00:00Z","body":"Notes with \"quotes\" and \u00e9","assets":[
          {"name":"DeskPulse.exe","size":2560000,"browser_download_url":"https://github.com/DeskHunt/DeskPulse/releases/download/v1.1.0/DeskPulse.exe","digest":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"},
          {"name":"SHA256SUMS.txt","size":120,"browser_download_url":"https://github.com/DeskHunt/DeskPulse/releases/download/v1.1.0/SHA256SUMS.txt"}
      ]},
      {"tag_name":"v1.3.0","name":"Draft","draft":true,"prerelease":false,"published_at":"2026-12-21T10:00:00Z","body":"draft","assets":[]},
      {"tag_name":"release-2.0.0","name":"Bad tag","draft":false,"prerelease":false,"assets":[]},
      {"tag_name":"v1.0.10","name":"Old","draft":false,"prerelease":false,"published_at":"2026-11-01T10:00:00Z","body":"old","assets":[]},
      {"tag_name":"v1.0.9","name":"Older","draft":false,"prerelease":false,"assets":[]}
    ])JSON";
    std::vector<UpdaterCore::Release> releases;
    std::string err;
    CHECK(UpdaterCore::ParseReleasesJson(json, &releases, &err));
    CHECK(releases.size() == 6);
    const UpdaterCore::Release* latest = UpdaterCore::SelectLatestStable(releases);
    CHECK(latest != nullptr);
    if (latest) {
        CHECK(latest->tag == "v1.1.0");                      // draft, prerelease and malformed tags excluded
        CHECK(latest->versionValid);
        CHECK(latest->body == "Notes with \"quotes\" and \xC3\xA9");
        const UpdaterCore::Asset* exe = UpdaterCore::FindAsset(*latest, "DeskPulse.exe");
        CHECK(exe != nullptr);
        if (exe) {
            CHECK(exe->size == 2560000);
            CHECK(UpdaterCore::IsOfficialReleaseAssetUrl(exe->url, UpdaterCore::kOfficialRepo, latest->tag, "DeskPulse.exe"));
            CHECK(!UpdaterCore::IsOfficialReleaseAssetUrl("http://github.com/DeskHunt/DeskPulse/releases/download/v1.1.0/DeskPulse.exe",
                                                          UpdaterCore::kOfficialRepo, latest->tag, "DeskPulse.exe"));
            CHECK(!UpdaterCore::IsOfficialReleaseAssetUrl("https://github.com/evil/DeskPulse/releases/download/v1.1.0/DeskPulse.exe",
                                                          UpdaterCore::kOfficialRepo, latest->tag, "DeskPulse.exe"));
            CHECK(!UpdaterCore::IsOfficialReleaseAssetUrl("https://github.com/DeskHunt/DeskPulse/releases/download/v1.0.10/DeskPulse.exe",
                                                          UpdaterCore::kOfficialRepo, latest->tag, "DeskPulse.exe"));
            CHECK(!UpdaterCore::IsOfficialReleaseAssetUrl("https://github.com/DeskHunt/DeskPulse/releases/download/v1.1.0/Other.exe",
                                                          UpdaterCore::kOfficialRepo, latest->tag, "DeskPulse.exe"));
            CHECK(!UpdaterCore::IsOfficialReleaseAssetUrl("https://github.com/DeskHunt/DeskPulse/releases/download/v1.1.0/DeskPulse.exe?x=1",
                                                          UpdaterCore::kOfficialRepo, latest->tag, "DeskPulse.exe"));
        }
        CHECK(UpdaterCore::FindAsset(*latest, "Other.exe") == nullptr);
    }

    std::vector<UpdaterCore::Release> empty;
    CHECK(UpdaterCore::SelectLatestStable(empty) == nullptr);
    std::vector<UpdaterCore::Release> onlyBad;
    CHECK(UpdaterCore::ParseReleasesJson(R"JSON([{"tag_name":"v1.0.0-rc1","prerelease":false,"draft":false}])JSON", &onlyBad));
    CHECK(UpdaterCore::SelectLatestStable(onlyBad) == nullptr);
    CHECK(!UpdaterCore::ParseReleasesJson("{\"message\":\"rate limited\"}", &onlyBad));
    CHECK(!UpdaterCore::ParseReleasesJson("not json", &onlyBad));
    CHECK(UpdaterCore::ParseReleasesJson("[]", &onlyBad));
    // "v1.0.3" beats "v1.0.2" and "v0.9.9".
    CHECK(UpdaterCore::ParseReleasesJson(R"JSON([
        {"tag_name":"v1.0.2","draft":false,"prerelease":false},
        {"tag_name":"v1.0.3","draft":false,"prerelease":false},
        {"tag_name":"v0.9.9","draft":false,"prerelease":false}])JSON", &onlyBad));
    const UpdaterCore::Release* r = UpdaterCore::SelectLatestStable(onlyBad);
    CHECK(r && r->tag == "v1.0.3");
    // A release with draft=true and the highest version is never selected.
    CHECK(UpdaterCore::ParseReleasesJson(R"JSON([
        {"tag_name":"v9.9.9","draft":true,"prerelease":false},
        {"tag_name":"v1.1.0","draft":false,"prerelease":false}])JSON", &onlyBad));
    r = UpdaterCore::SelectLatestStable(onlyBad);
    CHECK(r && r->tag == "v1.1.0");
}

void TestShaPolicy() {
    const std::string h1(64, 'a');
    const std::string h2(64, 'b');
    std::map<std::string, std::string> sums;
    const std::string sumText =
        h1 + "  DeskPulse.exe\r\n" +
        "0000000000000000000000000000000000000000000000000000000000000000  DeskPulse-Portable.zip\n"
        "\n"
        "# comment\n"
        "garbage line\n";
    CHECK(UpdaterCore::ParseSha256Sums(sumText, &sums));
    CHECK(sums.size() == 2);
    CHECK(sums["DeskPulse.exe"] == h1);
    std::map<std::string, std::string> badSums;
    CHECK(!UpdaterCore::ParseSha256Sums("zzzz  DeskPulse.exe\n", &badSums));

    UpdaterCore::Asset asset;
    asset.name = "DeskPulse.exe";

    // Absent everywhere.
    UpdaterCore::HashDecision d = UpdaterCore::ResolveExpectedSha256(asset, nullptr);
    CHECK(!d.present() && !d.conflict);
    CHECK(UpdaterCore::DecideDownloadPolicy(true, d) == UpdaterCore::PolicyDecision::ManualDownloadOnly);
    CHECK(UpdaterCore::DecideDownloadPolicy(false, d) == UpdaterCore::PolicyDecision::BlockSource);
    CHECK(UpdaterCore::DecideInstallPolicy(true, d, false) == UpdaterCore::PolicyDecision::BlockNoHash);
    CHECK(UpdaterCore::DecideInstallPolicy(true, d, true) == UpdaterCore::PolicyDecision::BlockNoHash);

    // Digest from API only.
    asset.digest = "sha256:" + h1;
    d = UpdaterCore::ResolveExpectedSha256(asset, nullptr);
    CHECK(d.present() && !d.conflict && d.source == UpdaterCore::HashSource::ReleaseDigest && d.expectedHex == h1);
    CHECK(UpdaterCore::DecideDownloadPolicy(true, d) == UpdaterCore::PolicyDecision::AllowAutoDownload);
    CHECK(UpdaterCore::DecideDownloadPolicy(false, d) == UpdaterCore::PolicyDecision::BlockSource);
    CHECK(UpdaterCore::DecideInstallPolicy(true, d, true) == UpdaterCore::PolicyDecision::AllowInstall);
    CHECK(UpdaterCore::DecideInstallPolicy(true, d, false) == UpdaterCore::PolicyDecision::BlockMismatch);
    CHECK(UpdaterCore::DecideInstallPolicy(false, d, true) == UpdaterCore::PolicyDecision::BlockSource);

    // SHA256SUMS.txt only.
    asset.digest.clear();
    const std::string entry = h1;
    d = UpdaterCore::ResolveExpectedSha256(asset, &entry);
    CHECK(d.present() && !d.conflict && d.source == UpdaterCore::HashSource::ChecksumFile && d.expectedHex == h1);
    CHECK(UpdaterCore::DecideDownloadPolicy(true, d) == UpdaterCore::PolicyDecision::AllowAutoDownload);

    // Both agree (case-insensitive).
    asset.digest = "sha256:" + std::string(64, 'A');
    d = UpdaterCore::ResolveExpectedSha256(asset, &entry);
    CHECK(d.present() && !d.conflict && d.expectedHex == h1);

    // Both disagree -> conflict blocks download and install.
    const std::string other = h2;
    d = UpdaterCore::ResolveExpectedSha256(asset, &other);
    CHECK(d.conflict);
    CHECK(UpdaterCore::DecideDownloadPolicy(true, d) == UpdaterCore::PolicyDecision::BlockConflict);
    CHECK(UpdaterCore::DecideInstallPolicy(true, d, true) == UpdaterCore::PolicyDecision::BlockConflict);

    // Malformed digest -> conflict, never treated as "absent".
    asset.digest = "sha256:nothex";
    d = UpdaterCore::ResolveExpectedSha256(asset, nullptr);
    CHECK(d.conflict);
    asset.digest = "md5:" + h1;
    d = UpdaterCore::ResolveExpectedSha256(asset, nullptr);
    CHECK(d.conflict);

    CHECK(UpdaterCore::IsValidSha256Hex(h1));
    CHECK(!UpdaterCore::IsValidSha256Hex(h1.substr(0, 63)));
    CHECK(!UpdaterCore::IsValidSha256Hex(std::string(64, 'z')));
}

void TestPe() {
    std::vector<uint8_t> pe(0x200, 0);
    pe[0] = 'M'; pe[1] = 'Z';
    pe[0x3C] = 0x80;
    pe[0x80] = 'P'; pe[0x81] = 'E';
    pe[0x84] = 0x64; pe[0x85] = 0x86;   // machine 0x8664
    pe[0x80 + 24] = 0x0B; pe[0x80 + 25] = 0x02;  // PE32+ magic 0x20B
    CHECK(UpdaterCore::IsPeX64InMemory(pe.data(), pe.size()));
    CHECK(!UpdaterCore::IsPeX64InMemory(pe.data(), 0x40));  // truncated
    CHECK(!UpdaterCore::IsPeX64InMemory(nullptr, pe.size()));
    pe[0x84] = 0x4C; pe[0x85] = 0x01;   // x86 machine 0x14C
    CHECK(!UpdaterCore::IsPeX64InMemory(pe.data(), pe.size()));
    pe[0x84] = 0x64; pe[0x85] = 0x86;
    pe[0x80 + 24] = 0x0B; pe[0x80 + 25] = 0x01;  // PE32 magic
    CHECK(!UpdaterCore::IsPeX64InMemory(pe.data(), pe.size()));
    pe[0x80 + 24] = 0x0B; pe[0x80 + 25] = 0x02;
    pe[0x80] = 'X';
    CHECK(!UpdaterCore::IsPeX64InMemory(pe.data(), pe.size()));
    pe[0x80] = 'P';
    pe[0x3C] = 0x7F;  // lfanew too low
    CHECK(!UpdaterCore::IsPeX64InMemory(pe.data(), pe.size()));
}

void TestSrmPolicy() {
    using namespace DeskPulse::Srm;
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Cpu)] == 3000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Ram)] == 5000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Gpu)] == 5000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Disks)] == 10000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Network)] == 3000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Temperatures)] == 10000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Weather)] == 3600000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::Calendar)] == 1200000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::BluetoothState)] == 20000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::BluetoothBattery)] == 90000);
    CHECK(kTargetIntervalMs[static_cast<int>(Task::MediaProgress)] == 1000);
    CHECK(MigrateLegacyHardwareRefreshMs(0) == 0);
    CHECK(MigrateLegacyHardwareRefreshMs(1000) == 1000);
    CHECK(MigrateLegacyHardwareRefreshMs(99999) == 5000);
    CHECK(HardwareIntervalMs(Task::Cpu, 1000) == 3000);      // default legacy value does not slow targets
    CHECK(HardwareIntervalMs(Task::Cpu, 0) == 3000);
    CHECK(HardwareIntervalMs(Task::Cpu, 4000) == 4000);      // explicit slower cadence is kept
    CHECK(HardwareIntervalMs(Task::Disks, 4000) == 10000);   // still never faster than target

    Demand hidden;
    hidden.hardwareVisible = false;
    hidden.weatherEnabled = true;
    hidden.suspended = true;
    for (int i = 0; i < kTaskCount; ++i) {
        CHECK(!PlanFor(static_cast<Task>(i), hidden, 0).active);  // everything paused while parked
    }
    Demand hw;
    hw.hardwareVisible = true;
    CHECK(PlanFor(Task::Cpu, hw, 0).intervalMs == 3000);
    CHECK(PlanFor(Task::Ram, hw, 0).intervalMs == 5000);
    CHECK(PlanFor(Task::Disks, hw, 0).intervalMs == 10000);
    CHECK(!PlanFor(Task::Temperatures, hw, 0).active);  // reserved, no source yet
    Demand w;
    auto wp = PlanFor(Task::Weather, w, 0);
    CHECK(wp.active && wp.intervalMs == 60 * 60 * 1000);
    Demand media;
    media.mediaPlaying = true;
    CHECK(PlanFor(Task::MediaProgress, media, 0).active);
    media.mediaPlaying = false;
    CHECK(!PlanFor(Task::MediaProgress, media, 0).active);
    Demand timer;
    timer.timerRunning = true;
    CHECK(PlanFor(Task::TimerDeadline, timer, 0).active);
    timer.locked = true;
    CHECK(PlanFor(Task::TimerDeadline, timer, 0).active);   // deadline still fires while locked
    Demand hwLocked;
    hwLocked.hardwareVisible = true;
    hwLocked.locked = true;
    CHECK(!PlanFor(Task::Cpu, hwLocked, 0).active);
    Demand bt;
    bt.bluetoothBatteryNeeded = true;
    CHECK(PlanFor(Task::BluetoothBattery, bt, 0).intervalMs == 90000);
    bt.bluetoothFallbackNeeded = false;
    CHECK(!PlanFor(Task::BluetoothState, bt, 0).active);
    bt.bluetoothFallbackNeeded = true;
    CHECK(PlanFor(Task::BluetoothState, bt, 0).active);
    bt.suspended = true;
    CHECK(!PlanFor(Task::BluetoothState, bt, 0).active);

    CHECK(BackoffDelayMs(0, 60000, 900000) == 60000);
    CHECK(BackoffDelayMs(1, 60000, 900000) == 120000);
    CHECK(BackoffDelayMs(2, 60000, 900000) == 240000);
    CHECK(BackoffDelayMs(3, 60000, 900000) == 480000);
    CHECK(BackoffDelayMs(4, 60000, 900000) == 900000);
    CHECK(BackoffDelayMs(99, 60000, 900000) == 900000);
    CHECK(BackoffDelayMs(-5, 1000, 5000) == 1000);
}

void TestScheduler() {
    using namespace DeskPulse::Srm;
    SchedulerCore sc;
    SchedulerCore* s = &sc;
    const Task cpu = Task::Cpu;
    TaskPlan p; p.active = true; p.intervalMs = 3000;
    s->SetPlan(cpu, p, 1000);
    CHECK(s->MsUntilNextDue(1000) == 0);          // first activation is due immediately
    CHECK(s->PickDue(1000) == static_cast<int>(cpu));
    CHECK(s->Begin(cpu, 1000));
    CHECK(!s->Begin(cpu, 1000));                  // single-flight: cannot start twice
    CHECK(s->PickDue(2000) == -1);                // in flight => not picked
    // Triggers while in flight coalesce into one pending rerun.
    s->Trigger(cpu, 1100);
    s->Trigger(cpu, 1200);
    s->Trigger(cpu, 1300);
    CHECK(s->Info(cpu).coalescedTriggers == 1);
    CHECK(s->Info(cpu).pendingTrigger);
    s->End(cpu, 1500, true);
    CHECK(!s->Info(cpu).inFlight);
    CHECK(s->Info(cpu).nextDueMs == 1500);        // pending trigger schedules an immediate single rerun
    CHECK(s->Begin(cpu, 1500));
    CHECK(s->PickDue(1501) == -1);                // trigger was consumed; no backlog
    s->End(cpu, 1600, true);
    CHECK(s->Info(cpu).nextDueMs == 4600);        // regular 3 s interval after success
    CHECK(s->PickDue(4599) == -1);
    CHECK(s->PickDue(4600) == static_cast<int>(cpu));

    // Failure backoff: base=interval, doubles per consecutive failure.
    CHECK(s->Begin(cpu, 4600));
    s->End(cpu, 4700, false, 3000, 12000);
    CHECK(s->Info(cpu).consecutiveFailures == 1);
    CHECK(s->Info(cpu).nextDueMs == 4700 + 3000);
    CHECK(s->Begin(cpu, 7700));
    s->End(cpu, 7800, false, 3000, 12000);
    CHECK(s->Info(cpu).consecutiveFailures == 2);
    CHECK(s->Info(cpu).nextDueMs == 7800 + 6000);
    CHECK(s->Begin(cpu, 13800));
    s->End(cpu, 13900, true, 3000, 12000);
    CHECK(s->Info(cpu).consecutiveFailures == 0);
    CHECK(s->Info(cpu).nextDueMs == 13900 + 3000);

    // Deactivating pauses; reactivating runs immediately once.
    TaskPlan off; off.active = false;
    s->SetPlan(cpu, off, 20000);
    CHECK(s->PickDue(20000) == -1);
    s->Trigger(cpu, 20000);
    CHECK(s->PickDue(20000) == -1);
    s->SetPlan(cpu, p, 20000);
    CHECK(s->PickDue(20000) == static_cast<int>(cpu));

    // Resume from sleep: in-flight cleared, missed periods collapse to one run
    // per task, tasks are then picked one at a time (no simultaneous burst).
    SchedulerCore s2;
    TaskPlan ram; ram.active = true; ram.intervalMs = 5000;
    s2.SetPlan(Task::Cpu, p, 0);
    s2.SetPlan(Task::Ram, ram, 0);
    CHECK(s2.Begin(Task::Cpu, 0));
    CHECK(s2.Begin(Task::Ram, 0));
    s2.OnResume(3600000);
    CHECK(!s2.Info(Task::Cpu).inFlight && !s2.Info(Task::Ram).inFlight);
    CHECK(s2.Info(Task::Cpu).nextDueMs == 3600000);
    CHECK(s2.Info(Task::Ram).nextDueMs == 3600000);
    const int first = s2.PickDue(3600000);
    CHECK(first == static_cast<int>(Task::Cpu) || first == static_cast<int>(Task::Ram));
    CHECK(s2.Begin(static_cast<Task>(first), 3600000));
    const int second = s2.PickDue(3600000);
    CHECK(second == static_cast<int>(first == static_cast<int>(Task::Cpu) ? Task::Ram : Task::Cpu));
    s2.End(static_cast<Task>(first), 3600000, true);
    CHECK(s2.Begin(static_cast<Task>(second), 3600000));
    s2.End(static_cast<Task>(second), 3600000, true);
    CHECK(s2.Info(Task::Cpu).nextDueMs == 3600000 + 3000);
    CHECK(s2.Info(Task::Ram).nextDueMs == 3600000 + 5000);
    CHECK(s2.PickDue(3600500) == -1);
    CHECK(s2.PickDue(3603000) == static_cast<int>(Task::Cpu));
    CHECK(s2.PickDue(3605000) == static_cast<int>(Task::Cpu));  // CPU still due (not begun); earliest first
    CHECK(s2.Begin(Task::Cpu, 3605000));
    CHECK(s2.PickDue(3605000) == static_cast<int>(Task::Ram));

    // Manual trigger with spacing never lands earlier than lastStart+spacing.
    SchedulerCore s3;
    TaskPlan weather;
    weather.active = true;
    weather.intervalMs = 3600000;
    s3.SetPlan(Task::Weather, weather, 0);
    CHECK(s3.Begin(Task::Weather, 0));
    s3.End(Task::Weather, 100, true);
    s3.Trigger(Task::Weather, 200, 60000);
    CHECK(s3.Info(Task::Weather).nextDueMs == 60000);
    CHECK(s3.PickDue(59999) == -1);
    CHECK(s3.PickDue(60000) == static_cast<int>(Task::Weather));
    // Pending trigger overrides failure backoff (explicit request), then normal cadence resumes.
    CHECK(s3.Begin(Task::Weather, 60000));
    s3.Trigger(Task::Weather, 60100, 0);
    s3.End(Task::Weather, 60200, false, 60000, 900000);
    CHECK(s3.Info(Task::Weather).nextDueMs == 60200);
}

void TestMonthly() {
    using namespace DeskPulse::Srm;
    CHECK(YearMonth(2026, 12) == 202612);
    CHECK(!ShouldRunMonthlyCheck(false, 0, 202612));
    CHECK(ShouldRunMonthlyCheck(true, 0, 202612));
    CHECK(!ShouldRunMonthlyCheck(true, 202612, 202612));   // same month: never twice
    CHECK(ShouldRunMonthlyCheck(true, 202611, 202612));    // new month
    CHECK(ShouldRunMonthlyCheck(true, 202612, 202701));    // year rollover
    CHECK(ShouldRunMonthlyCheck(true, 202601, 202612));    // missed months: catch-up at next launch
    CHECK(!ShouldRunMonthlyCheck(true, 202701, 202612));   // clock went backwards: do not run repeatedly
}

void TestScenes() {
    using namespace DeskPulse::Scenes;
    CHECK(kSceneCount == 9);
    CHECK(kScenes.size() == 9);
    CHECK(kSceneCount == 9);
    CHECK(std::wstring(Def(Id::Watch).stableId) == L"watch");
    CHECK(std::wstring(Def(Id::Clipboard).stableId) == L"clipboard");
    CHECK(std::wstring(Def(Id::Calendar).stableId) == L"calendar");
    CHECK(std::wstring(Def(Id::Weather).stableId) == L"weather");
    CHECK(Def(Id::Calendar).settingsPage == SettingsPage::CalendarWeather);
    CHECK(Def(Id::Weather).settingsPage == SettingsPage::CalendarWeather);
    CHECK(Def(Id::Calendar).toggleKey == Def(Id::Weather).toggleKey);
    CHECK(Def(Id::DeskTimer).settingsPage == SettingsPage::DeskTimer);
    CHECK(static_cast<int>(SettingsPage::Updates) == 10);
    CHECK(FindIndexByStableId(L"hardware") == static_cast<int>(Id::SystemMonitor));
    CHECK(FindIndexByStableId(L"calendar") == static_cast<int>(Id::Calendar));
    CHECK(FindIndexByStableId(L"weather") == static_cast<int>(Id::Weather));
    CHECK(FindIndexByStableId(L"nope") == -1);
    CHECK(IsSceneToggleKey(L"Modules.TimerModule"));
    CHECK(IsSceneToggleKey(L"Modules.CalendarWeatherTab"));
    CHECK(!IsSceneToggleKey(L"Modules.Media"));
    for (int i = 0; i < kSceneCount; ++i) {
        CHECK(static_cast<int>(kScenes[static_cast<size_t>(i)].settingsPage) != static_cast<int>(SettingsPage::Main));
        CHECK(DefAt(i).id == static_cast<Id>(i));
    }
    // Default order: Watch first, Calendar then Weather adjacent, rest unchanged.
    const std::vector<Id> def = DefaultOrder();
    CHECK(def.size() == 9);
    CHECK(def[0] == Id::Watch && def[8] == Id::Clipboard);
    CHECK(def[4] == Id::Calendar && def[5] == Id::Weather && def[6] == Id::DeskTimer);

    // Mode visibility: calendar / weather / both.
    CHECK(ModeShowsCalendar(L"calendar") && !ModeShowsWeather(L"calendar"));
    CHECK(!ModeShowsCalendar(L"weather") && ModeShowsWeather(L"weather"));
    CHECK(ModeShowsCalendar(L"both") && ModeShowsWeather(L"both"));
    CHECK(ModeShowsScene(Id::Watch, L"calendar") && !ModeShowsScene(Id::Weather, L"calendar"));
    CHECK(ModeShowsScene(Id::Calendar, L"weather") == false && ModeShowsScene(Id::Weather, L"weather"));
    CHECK(ModeShowsScene(Id::Calendar, L"both") && ModeShowsScene(Id::Weather, L"both"));

    // Legacy order without "watch": Watch is prepended, removed tokens ignored.
    const std::vector<Id> legacy = ParseOrder(L"volume,airquality,hardware,transfers,lyrics,clipboard");
    CHECK(legacy.front() == Id::Watch);
    CHECK(legacy[1] == Id::Volume);
    CHECK(legacy[2] == Id::SystemMonitor);
    CHECK(legacy[3] == Id::Clipboard);
    CHECK(legacy.size() == 9);
    for (Id id : def) {  // every registered scene appears exactly once
        CHECK(std::count(legacy.begin(), legacy.end(), id) == 1);
    }
    // Watch is pinned first: user order of the other scenes is preserved,
    // duplicates collapse, missing scenes are appended in registry order.
    const std::vector<Id> custom = ParseOrder(L"clipboard,timer,clipboard,watch,volume");
    CHECK(custom.size() == 9);
    CHECK(custom[0] == Id::Watch);
    CHECK(custom[1] == Id::Clipboard && custom[2] == Id::DeskTimer && custom[3] == Id::Volume);
    CHECK(custom[4] == Id::SystemMonitor && custom[5] == Id::Bluetooth);
    CHECK(custom[6] == Id::Calendar && custom[7] == Id::Weather && custom[8] == Id::Files);
    CHECK(IsPinnedFirst(Id::Watch));
    CHECK(!CanMoveScene(Id::Watch));
    CHECK(CanMoveScene(Id::Volume) && CanMoveScene(Id::Clipboard));
    CHECK(!IsCalendarWeather(Id::Volume) && IsCalendarWeather(Id::Calendar) && IsCalendarWeather(Id::Weather));
    // Saved order that puts Watch later is normalized back to the first slot.
    const std::vector<Id> normalized = ParseOrder(L"volume,clipboard,watch,files,timer,bluetooth,hardware,calendarweather");
    CHECK(normalized[0] == Id::Watch);
    CHECK(normalized[1] == Id::Volume && normalized[2] == Id::Clipboard && normalized[3] == Id::Files);

    // Legacy combined token expands to an adjacent Calendar -> Weather pair at
    // the token's slot, even if Weather was written before Calendar.
    const std::vector<Id> legacyCombined = ParseOrder(L"watch,volume,calendarweather,timer,files,clipboard");
    CHECK(legacyCombined.size() == 9);
    CHECK(legacyCombined[2] == Id::Calendar && legacyCombined[3] == Id::Weather && legacyCombined[4] == Id::DeskTimer);
    const std::vector<Id> reversed = ParseOrder(L"watch,volume,weather,calendar,timer");
    CHECK(reversed.size() == 9 && reversed[2] == Id::Calendar && reversed[3] == Id::Weather);
    // Round-trip keeps Watch first and the pair adjacent in canonical order.
    const std::wstring serialized = SerializeOrder(custom);
    CHECK(serialized.rfind(L"watch,", 0) == 0);
    CHECK(serialized.find(L"calendar,weather") != std::wstring::npos);
    CHECK(ParseOrder(serialized) == custom);
    const std::wstring pairSerialized = SerializeOrder({Id::Weather, Id::Calendar, Id::Volume});
    CHECK(pairSerialized.rfind(L"watch,calendar,weather,volume,", 0) == 0);
    // Serializing a partial order still emits Watch first.
    CHECK(SerializeOrder({Id::Clipboard, Id::Volume}).rfind(L"watch,clipboard,volume,", 0) == 0);
    // Empty raw gives the default order.
    CHECK(ParseOrder(L"") == DefaultOrder());
    // Canonical tokens and aliases.
    CHECK(CanonicalIndexFromToken(L"  CLOCK ") == static_cast<int>(Id::Watch));
    CHECK(CanonicalIndexFromToken(L"filetray") == static_cast<int>(Id::Files));
    CHECK(CanonicalIndexFromToken(L"calendar") == static_cast<int>(Id::Calendar));
    CHECK(CanonicalIndexFromToken(L"weather") == static_cast<int>(Id::Weather));
    CHECK(CanonicalIndexFromToken(L"calendarweather") == static_cast<int>(Id::Calendar));
    CHECK(CanonicalIndexFromToken(L"calendar-weather") == static_cast<int>(Id::Calendar));
    CHECK(CanonicalIndexFromToken(L"transfers") == -1);
    CHECK(CanonicalIndexFromToken(L"airquality") == -1);
}

void TestStatusTexts() {
    using namespace DeskPulse::UpdaterCore;
    CHECK(std::wstring(StatusTextRu(CheckStatus::UpToDate)) == L"Установлена последняя версия");
    CHECK(std::wstring(StatusTextRu(CheckStatus::UpdateAvailable)) == L"Доступно обновление");
    CHECK(std::wstring(StatusTextRu(CheckStatus::Checking)) == L"Проверка…");
    CHECK(std::wstring(StatusTextRu(CheckStatus::CheckFailed)) == L"Не удалось проверить");
    CHECK(std::wstring(StatusTextRu(CheckStatus::Offline)) == L"Нет подключения к интернету");
    CHECK(std::wstring(StatusTextRu(CheckStatus::ReleaseInfoFailed)) == L"Не удалось получить сведения о релизе");
}

void TestBatteryAlerts() {
    using namespace DeskPulse::BatteryAlert;
    const Thresholds t = EffectiveThresholds(44, 15, 5);
    CHECK(t.warning == 44 && t.low == 15 && t.critical == 5);
    // Invalid/conflicting user values are sanitized and ordered by severity.
    const Thresholds conflict = EffectiveThresholds(10, 20, 15);
    CHECK(conflict.warning == 20 && conflict.low == 15 && conflict.critical == 10);
    const Thresholds invalid = EffectiveThresholds(0, 200, -1);
    CHECK(invalid.warning == 30 && invalid.low == 15 && invalid.critical == 5);

    // TZ key case: 45% -> 43% with the first threshold at 44% must fire
    // Warning even though 44% was never sampled.
    DeviceState s;
    UpdateResult r = Update(s, 45, t);
    CHECK(!r.alertRaised && s.activeLevel == Level::None);
    r = Update(s, 43, t);
    CHECK(r.alertRaised && r.newLevel == Level::Warning);
    CHECK(s.activeLevel == Level::Warning && s.activePercent == 43);
    // Continues falling: the same warning is not repeated on every poll.
    r = Update(s, 42, t);
    CHECK(!r.alertRaised && s.activeLevel == Level::Warning);
    r = Update(s, 41, t);
    CHECK(!r.alertRaised);
    // Hover acknowledges Warning; leaving the island clears it.
    CHECK(Acknowledge(s));
    CHECK(s.acknowledged);
    CHECK(!Acknowledge(s));  // already acknowledged
    CHECK(ClearAcknowledged(s));
    CHECK(s.activeLevel == Level::None);

    // Low threshold fires independently later in the same discharge cycle.
    r = Update(s, 15, t);
    CHECK(r.alertRaised && r.newLevel == Level::Low && s.activeLevel == Level::Low);
    CHECK(Acknowledge(s));
    CHECK(ClearAcknowledged(s));
    r = Update(s, 12, t);
    CHECK(!r.alertRaised && s.activeLevel == Level::None);

    // Critical fires independently, cannot be acknowledged by hover/click/leave.
    r = Update(s, 5, t);
    CHECK(r.alertRaised && r.newLevel == Level::Critical && s.activeLevel == Level::Critical);
    CHECK(!Acknowledge(s));
    CHECK(!ClearAcknowledged(s));
    CHECK(s.activeLevel == Level::Critical);

    // Rising percentage is NOT charging evidence when the source is Unknown:
    // no charging flag, no alert, but the active alert is cleared only as a
    // stale recovery above threshold + hysteresis, never as "charging".
    r = Update(s, 20, t);
    CHECK(!s.charging && !r.newlyCharging);
    CHECK(r.clearedAlert && r.clearedCritical && s.activeLevel == Level::None);
    r = Update(s, 19, t);
    CHECK(!s.charging && !r.newlyCharging && !r.alertRaised);
    // Even two consecutive rising readings do not confirm charging.
    r = Update(s, 20, t);
    CHECK(!s.charging && !r.newlyCharging);
    r = Update(s, 21, t);
    CHECK(!s.charging && !r.newlyCharging);
    // While charging no threshold fires, even when the level is below one.
    DeviceState sc;
    const Thresholds tw = EffectiveThresholds(50, 15, 5);
    Update(sc, 55, tw);
    Update(sc, 5, tw);
    CHECK(sc.activeLevel == Level::Critical);
    r = Update(sc, 5, tw, ChargingHint::Charging);
    CHECK(sc.charging && r.clearedCritical && sc.activeLevel == Level::None);
    r = Update(sc, 49, tw, ChargingHint::Charging);
    CHECK(!r.alertRaised && sc.activeLevel == Level::None && sc.charging);

    // Explicit system charging flag clears Critical immediately (even at 5%).
    DeviceState s2;
    Update(s2, 45, t);
    Update(s2, 5, t);
    CHECK(s2.activeLevel == Level::Critical);
    r = Update(s2, 5, t, ChargingHint::Charging);
    CHECK(s2.charging && r.clearedAlert && r.clearedCritical);
    CHECK(s2.activeLevel == Level::None);
    // After the charger is removed and the battery falls again, a new cycle fires.
    r = Update(s2, 50, t, ChargingHint::NotCharging);
    CHECK(!s2.charging && !r.alertRaised);
    r = Update(s2, 43, t);
    CHECK(r.alertRaised && r.newLevel == Level::Warning);

    // Jump through several thresholds: 16% -> 4% raises only Critical and
    // marks the intermediate Low level as handled for this cycle.
    DeviceState s3;
    const Thresholds tn = EffectiveThresholds(30, 15, 5);
    Update(s3, 45, tn);
    r = Update(s3, 16, tn);
    CHECK(r.alertRaised && r.newLevel == Level::Warning);
    r = Update(s3, 4, tn);
    CHECK(r.alertRaised && r.newLevel == Level::Critical);
    CHECK(s3.activeLevel == Level::Critical);
    CHECK((s3.notifiedMask & LevelBit(Level::Low)) != 0);

    // First reading already at/below a threshold raises the most severe one.
    DeviceState s5;
    r = Update(s5, 5, t);
    CHECK(r.alertRaised && r.newLevel == Level::Critical && s5.activeLevel == Level::Critical);

    // Escalation replaces a lower active alert for the same device.
    DeviceState s7;
    Update(s7, 45, t);
    Update(s7, 43, t);
    CHECK(s7.activeLevel == Level::Warning);
    r = Update(s7, 4, t);
    CHECK(r.alertRaised && r.newLevel == Level::Critical && s7.activeLevel == Level::Critical);

    // Recovery more than 2% above the threshold re-arms that level even without
    // a charging hint; the next crossing fires again.
    DeviceState s6;
    Update(s6, 45, t);
    Update(s6, 43, t);
    CHECK(Acknowledge(s6) && ClearAcknowledged(s6));
    r = Update(s6, 46, t);
    CHECK(!r.alertRaised && s6.activeLevel == Level::None);
    r = Update(s6, 43, t);
    CHECK(r.alertRaised && r.newLevel == Level::Warning);

    // Invalid readings are ignored (missing battery reads do not reset state).
    const int lastBefore = s6.lastPercent;
    r = Update(s6, -1, t);
    CHECK(!r.alertRaised && !r.activeChanged && s6.lastPercent == lastBefore && s6.activeLevel == Level::Warning);
    r = Update(s6, 101, t);
    CHECK(!r.alertRaised && !r.activeChanged && s6.lastPercent == lastBefore && s6.activeLevel == Level::Warning);

    // Two devices are independent: charging the mouse clears only the mouse's
    // Critical alert; the keyboard's Warning alert is untouched.
    DeviceState mouse, keyboard;
    Update(mouse, 45, t);
    Update(keyboard, 45, t);
    Update(mouse, 5, t);
    Update(keyboard, 43, t);
    CHECK(mouse.activeLevel == Level::Critical);
    CHECK(keyboard.activeLevel == Level::Warning);
    r = Update(mouse, 5, t, ChargingHint::Charging);
    CHECK(r.clearedCritical && mouse.activeLevel == Level::None);
    CHECK(keyboard.activeLevel == Level::Warning && keyboard.activePercent == 43);
    CHECK(Acknowledge(keyboard) && ClearAcknowledged(keyboard));
    CHECK(mouse.activeLevel == Level::None && keyboard.activeLevel == Level::None);

    // Changing a threshold re-evaluates that level against the new value.
    DeviceState s10;
    const Thresholds t50 = EffectiveThresholds(50, 15, 5);
    Update(s10, 43, t50);
    CHECK(s10.activeLevel == Level::Warning);
    CHECK(Acknowledge(s10) && ClearAcknowledged(s10));
    const Thresholds t40 = EffectiveThresholds(40, 15, 5);
    r = Update(s10, 43, t40);  // 43 is now above the 40% threshold
    CHECK(!r.alertRaised && s10.activeLevel == Level::None);
    r = Update(s10, 39, t40);
    CHECK(r.alertRaised && r.newLevel == Level::Warning);
    // Raising the threshold above the current reading fires on the next poll
    // even though the percentage did not change.
    DeviceState s11;
    const Thresholds t30 = EffectiveThresholds(30, 15, 5);
    Update(s11, 43, t30);
    CHECK(s11.activeLevel == Level::None);
    r = Update(s11, 43, t);
    CHECK(r.alertRaised && r.newLevel == Level::Warning);

    // Explicit charging stays while the source keeps reporting Charging on
    // flat readings; a later Unknown (lost/stale confirmation) clears it.
    DeviceState s9;
    Update(s9, 45, t);
    Update(s9, 5, t);
    r = Update(s9, 6, t, ChargingHint::Charging);
    CHECK(s9.charging && r.newlyCharging && s9.activeLevel == Level::None);
    r = Update(s9, 7, t, ChargingHint::Charging);
    CHECK(s9.charging && !r.alertRaised && s9.activeLevel == Level::None);
    r = Update(s9, 7, t, ChargingHint::Charging);
    CHECK(s9.charging && !r.newlyCharging);
    r = Update(s9, 7, t, ChargingHint::Unknown);
    CHECK(!s9.charging && !r.newlyCharging);
    r = Update(s9, 7, t, ChargingHint::Charging);
    CHECK(s9.charging && r.newlyCharging);
    r = Update(s9, 6, t, ChargingHint::NotCharging);
    CHECK(!s9.charging);
}

void TestMonitorLayout() {
    using namespace DeskPulse::MonitorLayout;
    const std::wstring id1 = L"DISPLAY#AAA#1";
    const std::wstring id2 = L"DISPLAY#BBB#2";
    const std::wstring id3 = L"DISPLAY#CCC#3";
    const std::vector<Monitor> two = {{id1, true}, {id2, false}};

    // All-monitors mode (and the default when no key is stored): every
    // connected display, role owner on the Windows primary.
    Selection s = Select(two, false, L"");
    CHECK(s.indices.size() == 2 && s.indices[0] == 0 && s.indices[1] == 1);
    CHECK(s.roleIndex == 0 && !s.fallback);

    // Primary may not be first in the list; role ownership follows the flag.
    const std::vector<Monitor> primarySecond = {{id2, false}, {id1, true}};
    s = Select(primarySecond, false, L"");
    CHECK(s.indices.size() == 2 && s.roleIndex == 1 && !s.fallback);
    const std::vector<Monitor> noPrimary = {{id2, false}, {id3, false}};
    s = Select(noPrimary, false, L"");
    CHECK(s.indices.size() == 2 && s.roleIndex == 0 && !s.fallback);

    // Single-monitor mode selects by stable id, not by list position.
    s = Select(two, true, id2);
    CHECK(s.indices.size() == 1 && s.indices[0] == 1 && s.roleIndex == 1);
    CHECK(!s.fallback);
    s = Select(primarySecond, true, id2);
    CHECK(s.indices.size() == 1 && s.indices[0] == 0 && s.roleIndex == 0);
    CHECK(!s.fallback);

    // No saved id yet in single mode: primary/first monitor, not a fallback error.
    s = Select(two, true, L"");
    CHECK(s.indices.size() == 1 && s.indices[0] == 0 && s.roleIndex == 0);
    CHECK(!s.fallback);

    // Saved monitor unavailable: safe fallback to primary, flagged for the UI.
    s = Select(two, true, id3);
    CHECK(s.indices.size() == 1 && s.indices[0] == 0 && s.roleIndex == 0);
    CHECK(s.fallback);
    // Without any primary flag the first available monitor is the fallback.
    const std::vector<Monitor> onlySecond = {{id2, false}};
    s = Select(onlySecond, true, id3);
    CHECK(s.indices.size() == 1 && s.indices[0] == 0 && s.fallback);

    // Reconnecting the saved monitor restores it on the next reconciliation
    // (the saved id was kept while the fallback was shown).
    const std::vector<Monitor> withReconnected = {{id1, true}, {id2, false}, {id3, false}};
    s = Select(withReconnected, true, id3);
    CHECK(s.indices.size() == 1 && s.indices[0] == 2 && s.roleIndex == 2);
    CHECK(!s.fallback);

    // Third monitor in all-monitors mode is added without changing the role.
    s = Select(withReconnected, false, id3);
    CHECK(s.indices.size() == 3 && s.roleIndex == 0 && !s.fallback);

    // Empty topology: no overlays, no crash.
    s = Select({}, false, id1);
    CHECK(s.indices.empty() && s.roleIndex == static_cast<size_t>(-1) && !s.fallback);
}

void TestCalendarWeatherModes() {
    using namespace DeskPulse::CalendarWeather;
    CHECK(Parse(L"") == Mode::Combined);
    CHECK(Parse(L"both") == Mode::Combined);
    CHECK(Parse(L"calendar") == Mode::Calendar);
    CHECK(Parse(L"CALENDAR") == Mode::Calendar);
    CHECK(Parse(L"weather") == Mode::Weather);
    CHECK(Parse(L"Weather") == Mode::Weather);
    CHECK(Parse(L"bogus") == Mode::Combined);
    CHECK(StableId(Mode::Calendar) == std::wstring(L"calendar"));
    CHECK(StableId(Mode::Weather) == std::wstring(L"weather"));
    CHECK(StableId(Mode::Combined) == std::wstring(L"both"));
    for (Mode m : {Mode::Calendar, Mode::Weather, Mode::Combined}) CHECK(Parse(StableId(m)) == m);
}

void TestWatchClockStyles() {
    using namespace DeskPulse::WatchClock;
    CHECK(Parse(L"") == Style::None);
    CHECK(Parse(L"none") == Style::None);
    CHECK(Parse(L"arabic") == Style::Arabic);
    CHECK(Parse(L"ARABIC") == Style::Arabic);
    CHECK(Parse(L"roman") == Style::Roman);
    CHECK(Parse(L"Weather") == Style::Weather);
    CHECK(Parse(L"weather ") == Style::None);      // no trimming of corrupt values
    CHECK(Parse(L"unknown") == Style::None);       // corrupt value -> existing default
    CHECK(Parse(L"4") == Style::None);
    CHECK(StableId(Style::None) == std::wstring(L"none"));
    CHECK(StableId(Style::Arabic) == std::wstring(L"arabic"));
    CHECK(StableId(Style::Roman) == std::wstring(L"roman"));
    CHECK(StableId(Style::Weather) == std::wstring(L"weather"));
    for (Style s : {Style::None, Style::Arabic, Style::Roman, Style::Weather}) {
        CHECK(Parse(StableId(s)) == s);            // stored value round-trips
    }

    // Extensible profile registry: stable IDs grouped into collections.
    CHECK(kProfileCount == 4);
    CHECK(kCollectionCount == 1);
    CHECK(CollectionExists(L"mechanical"));
    CHECK(!CollectionExists(L"missing"));
    CHECK(ProfilesInCollection(L"mechanical") == kProfileCount);
    CHECK(ProfilesInCollection(L"missing") == 0);
    CHECK(DefaultProfile().face == Style::None);
    CHECK(std::wstring(DefaultId()) == L"none");
    CHECK(std::wstring(NormalizeId(L"")) == L"none");
    CHECK(std::wstring(NormalizeId(L"garbage")) == L"none");
    CHECK(std::wstring(NormalizeId(L"weather")) == L"weather");
    CHECK(!UsesWeather(L"none") && !UsesWeather(L"arabic") && !UsesWeather(L"roman"));
    CHECK(UsesWeather(L"weather"));
    CHECK(!UsesWeather(L"missing"));
    for (size_t i = 0; i < kProfileCount; ++i) {
        const Profile& p = kProfiles[i];
        CHECK(FindProfile(p.id) == &p);
        CHECK(CollectionExists(p.collectionId));
        CHECK(std::wstring(NormalizeId(p.id)) == p.id);
        CHECK(Resolve(p.id).face == p.face);
        CHECK(UsesWeather(p.id) == p.usesWeather);
    }
}

void TestBatteryCore() {
    using namespace DeskPulse::BatteryCore;

    // Power status mapping: desktop without battery is absent, never 0%.
    const Reading desktop = ParsePowerStatus(1, 128, 255, -1);
    CHECK(!desktop.present);
    CHECK(!desktop.HasReliableTime());
    CHECK(!ParsePowerStatus(1, 255, 255, -1).present);
    CHECK(!ParsePowerStatus(0, 128, 100, 3600).present);

    // Laptop on battery with a Windows time estimate.
    const Reading onBattery = ParsePowerStatus(0, 2, 35, 3600);
    CHECK(onBattery.present);
    CHECK(onBattery.status == Status::OnBattery);
    CHECK(onBattery.percent == 35);
    CHECK(onBattery.secondsRemaining == 3600);
    CHECK(onBattery.HasReliableTime());

    // Charging / plugged in: no remaining-time estimate is shown.
    const Reading charging = ParsePowerStatus(1, 8, 50, 1800);
    CHECK(charging.present);
    CHECK(charging.status == Status::Charging);
    CHECK(charging.percent == 50);
    CHECK(charging.charging);
    CHECK(!charging.HasReliableTime());
    const Reading plugged = ParsePowerStatus(1, 1, 100, -1);
    CHECK(plugged.present);
    CHECK(plugged.status == Status::PluggedIn);
    CHECK(!plugged.HasReliableTime());
    const Reading unknown = ParsePowerStatus(255, 0, 50, -1);
    CHECK(unknown.present);
    CHECK(unknown.status == Status::Unknown);
    CHECK(!unknown.HasReliableTime());

    // Unknown percent/time stay unknown; absurd >7d estimates are not shown.
    const Reading noPercent = ParsePowerStatus(0, 2, 255, -1);
    CHECK(noPercent.present);
    CHECK(noPercent.status == Status::OnBattery);
    CHECK(noPercent.percent == -1);
    CHECK(!noPercent.HasReliableTime());
    const Reading hugeTime = ParsePowerStatus(0, 2, 80, kMaxReliableSeconds + 1);
    CHECK(!hugeTime.HasReliableTime());
    CHECK(ParsePowerStatus(0, 2, 80, kMaxReliableSeconds).HasReliableTime());
    CHECK(ParsePowerStatus(0, 2, 80, 0).secondsRemaining == 0);
    CHECK(!ParsePowerStatus(0, 2, 80, 0).HasReliableTime());

    // Threshold validation / clamping.
    CHECK(ClampLowThreshold(0) == 5);
    CHECK(ClampLowThreshold(4) == 5);
    CHECK(ClampLowThreshold(20) == 20);
    CHECK(ClampLowThreshold(50) == 50);
    CHECK(ClampLowThreshold(51) == 50);
    CHECK(ClampCriticalThreshold(20, 10) == 10);
    CHECK(ClampCriticalThreshold(20, 30) == 19);   // strictly below low
    CHECK(ClampCriticalThreshold(20, 0) == 1);
    CHECK(ClampCriticalThreshold(5, 10) == 4);     // smallest allowed low -> max critical 4
    CHECK(ClampCriticalThreshold(50, 30) == 25);   // critical upper bound 25
    const NotifySettings normalized = NormalizeSettings({true, 99, true, 99, false, false});
    CHECK(normalized.lowThreshold == 50);
    CHECK(normalized.criticalThreshold == 25);

    // Low/critical warnings: once per cycle, critical dominates a single-step crossing.
    NotifySettings ns;
    ns.lowThreshold = 20;
    ns.criticalThreshold = 10;
    ns.lowEnabled = true;
    ns.criticalEnabled = true;
    ns.notifyChargerConnected = false;
    ns.notifyChargerDisconnected = false;
    Notifier n;
    auto feed = [&](Status st, int pct, int sec = -1) {
        Reading r;
        r.present = true;
        r.status = st;
        r.percent = pct;
        r.charging = st == Status::Charging;
        r.acOnline = st == Status::Charging || st == Status::PluggedIn;
        r.secondsRemaining = sec;
        return n.Update(r, ns);
    };
    Events e = feed(Status::OnBattery, 25);
    CHECK(!e.Any());
    CHECK(!feed(Status::OnBattery, 21).low);
    e = feed(Status::OnBattery, 20);
    CHECK(e.low && !e.critical && !e.chargerDisconnected && !e.chargerConnected);
    CHECK(!n.LowArmed());
    CHECK(n.CriticalArmed());
    CHECK(!feed(Status::OnBattery, 19).Any());
    CHECK(!feed(Status::OnBattery, 11).Any());
    e = feed(Status::OnBattery, 10);
    CHECK(e.critical && !e.low);
    CHECK(!n.CriticalArmed());
    CHECK(!feed(Status::OnBattery, 9).Any());
    CHECK(!feed(Status::OnBattery, 5).Any());

    // Charging above each threshold + hysteresis re-arms that level; just below does not.
    CHECK(!feed(Status::Charging, 14).Any());
    CHECK(!n.LowArmed());
    CHECK(!n.CriticalArmed());
    CHECK(!feed(Status::Charging, 15).Any());
    CHECK(n.CriticalArmed());
    CHECK(!n.LowArmed());
    CHECK(!feed(Status::Charging, 24).Any());
    CHECK(!n.LowArmed());
    CHECK(n.CriticalArmed());
    CHECK(!feed(Status::Charging, 25).Any());
    CHECK(n.LowArmed());
    CHECK(n.CriticalArmed());

    // A new discharge cycle re-arms both levels.
    e = feed(Status::OnBattery, 16);
    CHECK(e.low && !e.critical);
    e = feed(Status::OnBattery, 8);
    CHECK(e.critical && !e.low);
    e = feed(Status::Charging, 12);   // plug in (not enough to re-arm by hysteresis)
    CHECK(!e.Any());
    CHECK(!n.CriticalArmed());
    e = feed(Status::OnBattery, 12);  // new cycle at 12%: low warning can appear again
    CHECK(e.low && !e.critical);
    e = feed(Status::OnBattery, 10);  // critical has its own distinct warning
    CHECK(e.critical && !e.low);
    CHECK(!n.CriticalArmed());

    // A one-step jump across both thresholds emits only the distinct critical warning.
    Notifier jump;
    auto feedJump = [&](Status st, int pct) {
        Reading r;
        r.present = true;
        r.status = st;
        r.percent = pct;
        r.charging = st == Status::Charging;
        r.acOnline = st == Status::Charging || st == Status::PluggedIn;
        return jump.Update(r, ns);
    };
    CHECK(!feedJump(Status::OnBattery, 30).Any());
    e = feedJump(Status::OnBattery, 8);
    CHECK(e.critical && !e.low);

    // Critical disabled: low still works; low disabled: critical still works.
    NotifySettings lowOff = ns;
    lowOff.lowEnabled = false;
    Notifier lowOffNotifier;
    {
        Reading r; r.present = true; r.status = Status::OnBattery; r.percent = 15;
        e = lowOffNotifier.Update(r, lowOff);
        CHECK(!e.low && !e.critical);
        r.percent = 9;
        e = lowOffNotifier.Update(r, lowOff);
        CHECK(e.critical && !e.low);
    }
    NotifySettings critOff = ns;
    critOff.criticalEnabled = false;
    Notifier critOffNotifier;
    {
        Reading r; r.present = true; r.status = Status::OnBattery; r.percent = 15;
        e = critOffNotifier.Update(r, critOff);
        CHECK(e.low && !e.critical);
        r.percent = 5;
        e = critOffNotifier.Update(r, critOff);
        CHECK(!e.Any());
    }

    // Charger connect/disconnect toggles are independent and need a baseline.
    NotifySettings charger = ns;
    charger.notifyChargerConnected = true;
    charger.notifyChargerDisconnected = true;
    charger.lowEnabled = false;
    charger.criticalEnabled = false;
    Notifier cn;
    auto feedCharger = [&](Status st) {
        Reading r;
        r.present = true;
        r.status = st;
        r.percent = 70;
        r.charging = st == Status::Charging;
        r.acOnline = st == Status::Charging || st == Status::PluggedIn;
        return cn.Update(r, charger);
    };
    CHECK(!feedCharger(Status::PluggedIn).Any());     // first reading: baseline only
    e = feedCharger(Status::OnBattery);
    CHECK(e.chargerDisconnected && !e.chargerConnected && !e.low && !e.critical);
    CHECK(!feedCharger(Status::OnBattery).Any());
    e = feedCharger(Status::Charging);
    CHECK(e.chargerConnected && !e.chargerDisconnected);
    CHECK(!feedCharger(Status::Charging).Any());
    charger.notifyChargerConnected = false;
    charger.notifyChargerDisconnected = false;
    CHECK(!feedCharger(Status::OnBattery).Any());     // toggles off: no charger events
    e = feedCharger(Status::PluggedIn);
    CHECK(!e.Any());

    // Absent battery resets state and emits nothing; a later battery is a fresh cycle.
    {
        Reading absent;
        e = cn.Update(absent, charger);
        CHECK(!e.Any());
        CHECK(!cn.LowArmed() == false);
        Reading r; r.present = true; r.status = Status::OnBattery; r.percent = 5;
        e = cn.Update(r, ns);
        CHECK(e.critical && !e.low);  // ns low=20, crit=10: critical dominates a fresh cycle at 5%
    }

    // Deferred-event relevance (Do Not Disturb flush checks).
    const Reading lowReading = ParsePowerStatus(0, 2, 18, -1);
    CHECK(EventStillRelevant(true, false, false, false, lowReading, ns));
    CHECK(!EventStillRelevant(false, true, false, false, lowReading, ns));
    CHECK(!EventStillRelevant(true, false, false, false, charging, ns));
    CHECK(EventStillRelevant(false, true, false, false, ParsePowerStatus(0, 2, 9, -1), ns));
    NotifySettings lowDisabled = ns;
    lowDisabled.lowEnabled = false;
    CHECK(!EventStillRelevant(true, false, false, false, lowReading, lowDisabled));
    NotifySettings chargerRelevant = ns;
    chargerRelevant.notifyChargerConnected = true;
    chargerRelevant.notifyChargerDisconnected = true;
    CHECK(EventStillRelevant(false, false, true, false, charging, chargerRelevant));
    CHECK(!EventStillRelevant(false, false, true, false, charging, ns));
    CHECK(EventStillRelevant(false, false, false, true, onBattery, chargerRelevant));
    CHECK(!EventStillRelevant(false, false, false, true, onBattery, ns));
    CHECK(!EventStillRelevant(true, false, false, false, desktop, ns));
}

void TestBluetoothBatteryStatus() {
    using namespace DeskPulse::BluetoothBattery;
    auto eq = [](const wchar_t* a, const wchar_t* b) { return std::wcscmp(a, b) == 0; };

    // All five UI labels from the TZ.
    CHECK(eq(ChargeStatusLabel(false, ChargeState::Unknown), L"Нет данных о батарее"));
    CHECK(eq(ChargeStatusLabel(false, ChargeState::Charging), L"Нет данных о батарее"));
    CHECK(eq(ChargeStatusLabel(true, ChargeState::Unknown), L"Статус зарядки неизвестен"));
    CHECK(eq(ChargeStatusLabel(true, ChargeState::Charging), L"Заряжается"));
    CHECK(eq(ChargeStatusLabel(true, ChargeState::NotCharging), L"Не заряжается"));
    CHECK(eq(ChargeStatusLabel(true, ChargeState::Full), L"Заряд полный"));

    // Only explicit values from the source become a charge state.
    const StatusReading charging = FromWindowsBatteryStatus(3);
    CHECK(charging.state == ChargeState::Charging && charging.recognized);
    CHECK(charging.source == StatusSource::WindowsBatteryApi && charging.rawStatus == 3);
    const StatusReading discharging = FromWindowsBatteryStatus(1);
    CHECK(discharging.state == ChargeState::NotCharging && discharging.recognized);
    const StatusReading idle = FromWindowsBatteryStatus(2);
    CHECK(idle.state == ChargeState::NotCharging && idle.recognized);
    CHECK(idle.state != ChargeState::Full);  // Idle is not proof of a full charge
    const StatusReading notPresent = FromWindowsBatteryStatus(0);
    CHECK(notPresent.state == ChargeState::Unknown && !notPresent.recognized);
    const StatusReading unknownRaw = FromWindowsBatteryStatus(99);
    CHECK(unknownRaw.state == ChargeState::Unknown && !unknownRaw.recognized);

    // No data: no percent -> "Нет данных о батарее".
    DeviceBatteryState empty;
    CHECK(!empty.HasPercent() && eq(empty.Label(), L"Нет данных о батарее"));

    // Low percentage alone never means charging; percent-only sources stay unknown.
    DeviceBatteryState kbd;
    StatusReading noStatus;
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, noStatus);
    CHECK(kbd.HasPercent() && kbd.charge == ChargeState::Unknown);
    CHECK(eq(kbd.Label(), L"Статус зарядки неизвестен"));
    CHECK(kbd.percentSource == PercentSource::GattBatteryLevel);
    // Rising percentage (14 -> 15 -> 16) without an explicit source stays unknown.
    ApplyReading(kbd, 15, PercentSource::GattBatteryLevel, noStatus);
    CHECK(kbd.charge == ChargeState::Unknown);
    ApplyReading(kbd, 16, PercentSource::GattBatteryLevel, noStatus);
    CHECK(kbd.charge == ChargeState::Unknown && eq(kbd.Label(), L"Статус зарядки неизвестен"));

    // Explicit statuses are shown verbatim with the recorded source/raw value.
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, charging);
    CHECK(kbd.charge == ChargeState::Charging && kbd.rawChargeStatus == 3);
    CHECK(kbd.statusSource == StatusSource::WindowsBatteryApi);
    CHECK(eq(kbd.Label(), L"Заряжается"));
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, discharging);
    CHECK(eq(kbd.Label(), L"Не заряжается"));
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, idle);
    CHECK(eq(kbd.Label(), L"Не заряжается"));

    // Explicit Full is shown only when a source reports Full.
    StatusReading full;
    full.state = ChargeState::Full;
    full.source = StatusSource::WindowsBatteryApi;
    full.recognized = true;
    ApplyReading(kbd, 100, PercentSource::GattBatteryLevel, full);
    CHECK(kbd.charge == ChargeState::Full && eq(kbd.Label(), L"Заряд полный"));

    // A status API failure is unknown, records the HRESULT, and never reuses an
    // earlier explicit Charging value.
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, charging);
    StatusReading apiError;
    apiError.error = 0xD0000033u;
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, apiError);
    CHECK(kbd.charge == ChargeState::Unknown);
    CHECK(kbd.statusSource == StatusSource::None);
    CHECK(kbd.chargeStatusError == 0xD0000033u);
    CHECK(eq(kbd.Label(), L"Статус зарядки неизвестен"));

    // Stale status is reset after a failed fresh read; a last-known percent
    // may remain but is marked as cached and the charging claim disappears.
    ApplyReading(kbd, 14, PercentSource::GattBatteryLevel, charging);
    CHECK(eq(kbd.Label(), L"Заряжается"));
    ApplyReadFailure(kbd, 0x80000000u);
    CHECK(kbd.charge == ChargeState::Unknown);
    CHECK(kbd.statusSource == StatusSource::None);
    CHECK(kbd.rawChargeStatus == -1);
    CHECK(kbd.chargeStatusError == 0x80000000u);
    CHECK(kbd.percent == 14 && kbd.percentSource == PercentSource::LastKnownCache);
    CHECK(eq(kbd.Label(), L"Статус зарядки неизвестен"));
    DeviceBatteryState neverRead;
    ApplyReadFailure(neverRead, 0x80000000u);
    CHECK(!neverRead.HasPercent() && eq(neverRead.Label(), L"Нет данных о батарее"));

    // Disconnect/reconnect starts a fresh unknown status; only cached percent
    // may be carried over, never the old charging claim.
    DeviceBatteryState reconnect;
    ResetOnConnect(reconnect, 14);
    CHECK(reconnect.percent == 14 && reconnect.percentSource == PercentSource::LastKnownCache);
    CHECK(reconnect.charge == ChargeState::Unknown);
    CHECK(eq(reconnect.Label(), L"Статус зарядки неизвестен"));
    ApplyReading(reconnect, 14, PercentSource::GattBatteryLevel, charging);
    CHECK(eq(reconnect.Label(), L"Заряжается"));
    ResetOnConnect(reconnect, 14);
    CHECK(reconnect.charge == ChargeState::Unknown && reconnect.rawChargeStatus == -1);
    CHECK(eq(reconnect.Label(), L"Статус зарядки неизвестен"));

    // Two devices keep independent states and never share a charge status.
    DeviceBatteryState mouse;
    DeviceBatteryState keyboard;
    ApplyReading(mouse, 55, PercentSource::GattBatteryLevel, charging);
    ApplyReading(keyboard, 14, PercentSource::GattBatteryLevel, noStatus);
    CHECK(eq(mouse.Label(), L"Заряжается"));
    CHECK(eq(keyboard.Label(), L"Статус зарядки неизвестен"));
    ApplyReadFailure(mouse, 0xD0000033u);
    CHECK(eq(mouse.Label(), L"Статус зарядки неизвестен"));
    CHECK(eq(keyboard.Label(), L"Статус зарядки неизвестен"));
    ApplyReading(keyboard, 14, PercentSource::GattBatteryLevel, discharging);
    CHECK(eq(keyboard.Label(), L"Не заряжается"));
    CHECK(mouse.charge == ChargeState::Unknown);
}

void TestBluetoothChargeEstimate() {
    using namespace DeskPulse::BluetoothBattery;
    auto eq = [](const wchar_t* a, const wchar_t* b) { return std::wcscmp(a, b) == 0; };
    StatusReading noStatus;  // API reports no charging flag
    StatusReading charging = FromWindowsBatteryStatus(3);

    DeviceBatteryState kbd;
    // Baseline, then one rise: not enough until it persists across fresh reads.
    ApplyReading(kbd, 20, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    CHECK(kbd.charge == ChargeState::Unknown && eq(kbd.Label(), L"Статус зарядки неизвестен"));
    ApplyReading(kbd, 21, PercentSource::GattBatteryLevel, noStatus, 1200.0, true);
    CHECK(kbd.charge == ChargeState::Unknown);
    CHECK(kbd.estimator.hasCandidate && !kbd.estimator.estimated);

    // Second fresh reading at the elevated value after only 30 s is not
    // enough: confirmation needs >= 45 s and the baseline age >= 60 s.
    ApplyReading(kbd, 21, PercentSource::GattBatteryLevel, noStatus, 1230.0, true);
    CHECK(kbd.charge == ChargeState::Unknown);

    // Sustained value across the confirmation interval: labelled estimate,
    // never the confirmed "Заряжается" state or source.
    ApplyReading(kbd, 21, PercentSource::GattBatteryLevel, noStatus, 1260.0, true);
    CHECK(kbd.charge == ChargeState::EstimatedCharging);
    CHECK(kbd.estimator.estimated);
    CHECK(eq(kbd.Label(), L"Оценка: зарядка по росту батареи"));
    CHECK(!eq(kbd.Label(), L"Заряжается"));
    CHECK(kbd.statusSource == StatusSource::None);
    CHECK(kbd.lastDeltaPercent == 0);
    CHECK(kbd.lastIntervalSec == 30.0);

    // A single spike that falls back to the baseline must not estimate.
    DeviceBatteryState spike;
    ApplyReading(spike, 20, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    ApplyReading(spike, 21, PercentSource::GattBatteryLevel, noStatus, 1200.0, true);
    ApplyReading(spike, 20, PercentSource::GattBatteryLevel, noStatus, 1260.0, true);
    CHECK(spike.charge == ChargeState::Unknown);
    CHECK(!spike.estimator.estimated && !spike.estimator.hasCandidate);

    // A baseline that is too young is reset instead of judged.
    DeviceBatteryState young;
    ApplyReading(young, 30, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    ApplyReading(young, 31, PercentSource::GattBatteryLevel, noStatus, 1020.0, true);
    CHECK(young.charge == ChargeState::Unknown);
    CHECK(young.estimator.baselinePercent == 31 && young.estimator.baselineSince == 1020.0);
    CHECK(!young.estimator.hasCandidate && !young.estimator.estimated);

    // A burst of rising readings resets the confirmation window each time.
    DeviceBatteryState burst;
    ApplyReading(burst, 40, PercentSource::GattBatteryLevel, noStatus, 2000.0, true);
    ApplyReading(burst, 41, PercentSource::GattBatteryLevel, noStatus, 2100.0, true);
    ApplyReading(burst, 42, PercentSource::GattBatteryLevel, noStatus, 2110.0, true);
    ApplyReading(burst, 42, PercentSource::GattBatteryLevel, noStatus, 2150.0, true);
    CHECK(burst.charge == ChargeState::Unknown);  // only 40 s at the new value
    ApplyReading(burst, 42, PercentSource::GattBatteryLevel, noStatus, 2160.0, true);
    CHECK(burst.charge == ChargeState::EstimatedCharging);  // 50 s at 42

    // Cached / duplicate-timestamp readings never feed the estimate.
    DeviceBatteryState cachedOnly;
    ApplyReading(cachedOnly, 20, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    ApplyReading(cachedOnly, 23, PercentSource::GattBatteryLevelCached, noStatus, 1200.0, true);
    CHECK(cachedOnly.charge == ChargeState::Unknown);
    CHECK(!cachedOnly.estimator.estimated && !cachedOnly.estimator.hasCandidate);
    DeviceBatteryState sameTime;
    ApplyReading(sameTime, 20, PercentSource::GattBatteryLevel, noStatus, 500.0, true);
    ApplyReading(sameTime, 26, PercentSource::GattBatteryLevel, noStatus, 500.0, true);
    CHECK(sameTime.charge == ChargeState::Unknown && !sameTime.estimator.hasCandidate);

    // A decrease resets the estimate and restarts the history.
    ApplyReading(kbd, 20, PercentSource::GattBatteryLevel, noStatus, 1320.0, true);
    CHECK(kbd.charge == ChargeState::Unknown);
    CHECK(!kbd.estimator.estimated && !kbd.estimator.hasCandidate);
    CHECK(eq(kbd.Label(), L"Статус зарядки неизвестен"));

    // Re-establish, then prolonged flat readings make the estimate stale.
    ApplyReading(kbd, 30, PercentSource::GattBatteryLevel, noStatus, 2000.0, true);
    ApplyReading(kbd, 31, PercentSource::GattBatteryLevel, noStatus, 2200.0, true);
    ApplyReading(kbd, 31, PercentSource::GattBatteryLevel, noStatus, 2260.0, true);
    CHECK(kbd.charge == ChargeState::EstimatedCharging);
    const double lastGrowthAt = kbd.estimator.lastGrowthAt;
    ApplyReading(kbd, 31, PercentSource::GattBatteryLevel, noStatus,
                 lastGrowthAt + kEstimateHoldSec + 1.0, true);
    CHECK(kbd.charge == ChargeState::Unknown);
    CHECK(!kbd.estimator.estimated);

    // Further growth extends the hold window while already estimated.
    DeviceBatteryState grow;
    ApplyReading(grow, 50, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    ApplyReading(grow, 51, PercentSource::GattBatteryLevel, noStatus, 1200.0, true);
    ApplyReading(grow, 51, PercentSource::GattBatteryLevel, noStatus, 1260.0, true);
    CHECK(grow.charge == ChargeState::EstimatedCharging);
    const double firstGrowth = grow.estimator.lastGrowthAt;
    ApplyReading(grow, 52, PercentSource::GattBatteryLevel, noStatus, firstGrowth + 600.0, true);
    CHECK(grow.charge == ChargeState::EstimatedCharging);
    CHECK(grow.estimator.lastGrowthAt > firstGrowth);

    // A failed read or cached fallback resets an active estimate immediately.
    DeviceBatteryState fail;
    ApplyReading(fail, 40, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    ApplyReading(fail, 41, PercentSource::GattBatteryLevel, noStatus, 1200.0, true);
    ApplyReading(fail, 41, PercentSource::GattBatteryLevel, noStatus, 1260.0, true);
    CHECK(fail.charge == ChargeState::EstimatedCharging);
    ApplyReading(fail, 41, PercentSource::GattBatteryLevelCached, noStatus, 1320.0, true);
    CHECK(fail.charge == ChargeState::Unknown && !fail.estimator.estimated);
    ApplyReading(fail, 40, PercentSource::GattBatteryLevel, noStatus, 1400.0, true);
    ApplyReading(fail, 41, PercentSource::GattBatteryLevel, noStatus, 1600.0, true);
    ApplyReading(fail, 41, PercentSource::GattBatteryLevel, noStatus, 1660.0, true);
    CHECK(fail.charge == ChargeState::EstimatedCharging);
    ApplyReadFailure(fail, 0x80000000u, 1720.0);
    CHECK(fail.charge == ChargeState::Unknown && !fail.estimator.estimated);

    // Explicit direct status always wins and clears the estimate history.
    DeviceBatteryState direct;
    ApplyReading(direct, 50, PercentSource::GattBatteryLevel, noStatus, 1000.0, true);
    ApplyReading(direct, 51, PercentSource::GattBatteryLevel, noStatus, 1200.0, true);
    ApplyReading(direct, 51, PercentSource::GattBatteryLevel, noStatus, 1260.0, true);
    CHECK(direct.charge == ChargeState::EstimatedCharging);
    ApplyReading(direct, 51, PercentSource::GattBatteryLevel, charging, 1320.0, true);
    CHECK(direct.charge == ChargeState::Charging && eq(direct.Label(), L"Заряжается"));
    CHECK(direct.estimator.lastPercent == -1 && !direct.estimator.estimated);
    ApplyReading(direct, 52, PercentSource::GattBatteryLevel, noStatus, 1380.0, true);
    CHECK(direct.charge == ChargeState::Unknown);  // history was cleared; no instant estimate

    // Two devices never share estimate history or a status.
    DeviceBatteryState mouse;
    DeviceBatteryState keyboard;
    ApplyReading(mouse, 70, PercentSource::GattBatteryLevel, noStatus, 3000.0, true);
    ApplyReading(mouse, 71, PercentSource::GattBatteryLevel, noStatus, 3200.0, true);
    ApplyReading(mouse, 71, PercentSource::GattBatteryLevel, noStatus, 3260.0, true);
    ApplyReading(keyboard, 70, PercentSource::GattBatteryLevel, noStatus, 3000.0, true);
    ApplyReading(keyboard, 70, PercentSource::GattBatteryLevel, noStatus, 3200.0, true);
    CHECK(mouse.charge == ChargeState::EstimatedCharging);
    CHECK(keyboard.charge == ChargeState::Unknown);
    ApplyReading(mouse, 71, PercentSource::GattBatteryLevel, noStatus, 3320.0, true);
    ApplyReadFailure(keyboard, 0x80000000u, 3380.0);
    CHECK(keyboard.charge == ChargeState::Unknown);
    CHECK(mouse.charge == ChargeState::EstimatedCharging);
}

void TestWatchMechanism() {
    using namespace DeskPulse::WatchMechanism;
    auto closeEnough = [](float a, float b) { return std::fabs(a - b) < 0.0005f; };
    const HandAngles noon = AnglesFor(12, 0, 0);
    CHECK(closeEnough(noon.hour, 0.0f) && closeEnough(noon.minute, 0.0f) && closeEnough(noon.second, 0.0f));
    const HandAngles night = AnglesFor(0, 0, 0);
    CHECK(closeEnough(night.hour, 0.0f));
    const HandAngles three = AnglesFor(3, 0, 0);
    CHECK(closeEnough(three.hour, kPi * 0.5f));
    const HandAngles halfPastSix = AnglesFor(6, 30, 15);
    const float sixMinutes = 30.0f + 15.0f / 60.0f;
    CHECK(closeEnough(halfPastSix.hour, (6.0f + sixMinutes / 60.0f) / 12.0f * 2.0f * kPi));
    CHECK(closeEnough(halfPastSix.minute, sixMinutes / 60.0f * 2.0f * kPi));
    CHECK(closeEnough(halfPastSix.second, kPi * 0.5f));
    const HandAngles quarter = AnglesFor(15, 45, 30);
    const float quarterMinutes = 45.0f + 30.0f / 60.0f;
    CHECK(closeEnough(quarter.hour, (3.0f + quarterMinutes / 60.0f) / 12.0f * 2.0f * kPi));
    CHECK(closeEnough(quarter.minute, quarterMinutes / 60.0f * 2.0f * kPi));
    CHECK(closeEnough(quarter.second, kPi));
}

}  // namespace

int main() {
    std::printf("DeskPulse core tests\n");
    TestVersions();
    TestReleases();
    TestShaPolicy();
    TestPe();
    TestSrmPolicy();
    TestScheduler();
    TestMonthly();
    TestScenes();
    TestStatusTexts();
    TestBatteryAlerts();
    TestBatteryCore();
    TestBluetoothBatteryStatus();
    TestBluetoothChargeEstimate();
    TestMonitorLayout();
    TestCalendarWeatherModes();
    TestWatchClockStyles();
    TestWatchMechanism();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
