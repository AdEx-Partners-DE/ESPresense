#include "Updater.h"

#include <cstring>
#include <errno.h>

#include "EspOta.h"
#include "GUI.h"
#include "HttpWebServer.h"
#include "OtaGuardLogic.h"
#include "Settings.h"
#include "defaults.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "globals.h"
#include "mqtt.h"
#include "nvs.h"

namespace Updater {

bool autoUpdateEnabled, prerelease, arduinoOtaEnabled;
unsigned long lastFirmwareCheck = 0;
unsigned short autoUpdateAttempts = 0;
std::string updateUrl;

std::string getFirmwareUrl() {
#ifdef FIRMWARE
    if (!prerelease) return "https://github.com/ESPresense/ESPresense/releases/latest/download/" FIRMWARE ".bin";
#ifdef BRANCH
    return "https://espresense.com/artifacts/latest/download/" BRANCH "/" FIRMWARE ".bin";
#else
    return "https://espresense.com/releases/latest-any/download/" FIRMWARE ".bin";
#endif
#else
    return "https://github.com/ESPresense/ESPresense/releases/latest/download/esp32.bin";
#endif
}

std::string getVersionMarker() {
#if defined(BRANCH) && defined(RUN_ID)
    // Branch artifacts redirect to /artifacts/download/runs/<run id>/, which never names the
    // commit; matching VERSION there would find an "update" to the running build every check.
    if (prerelease) return "/runs/" RUN_ID "/";
#endif
#ifdef VERSION
    return std::string("/") + VERSION + "/";
#else
    return "";
#endif
}

static const char* userAgent() {
#ifdef VERSION
    return "ESPresense/" VERSION;
#else
    return "ESPresense/0.0";
#endif
}

namespace {
std::string location;
esp_err_t headEvent(esp_http_client_event_t* ev) {
    if (ev->event_id == HTTP_EVENT_ON_HEADER && strcasecmp(ev->header_key, "Location") == 0) location = ev->header_value;
    return ESP_OK;
}
}  // namespace

// HEAD the release URL without following the redirect: a Location that lacks our version
// marker is a newer build. Store it and reboot into the update path.
void checkForUpdates() {
    // Disabled in fork builds so upstream releases never silently overwrite pinned fleet firmware.
    Log.println("Auto-update check disabled in fork build (use explicit /update URL for OTA).");
    return;
}

// The last HTTP status seen while updating, so a failure can say 404 rather than ESP_FAIL.
static int updateStatus = 0;
static esp_err_t updateEvent(esp_http_client_event_t* ev) {
    // status_code is only set after the last ON_HEADER fires; every close (redirect hop, failure) comes after it.
    if (ev->event_id == HTTP_EVENT_DISCONNECTED) updateStatus = esp_http_client_get_status_code(ev->client);
    return ESP_OK;
}

// A failed update must not stick: /update would retry on every boot, and a node that attempted
// one comes up with BLE scanning dead for that boot (seen on C3 and S3). Drop the request and
// restart clean; the next auto-update check (or a new update command) tries again.
// The failure happens in early boot where nobody sees the log, so keep why for SendOnline to publish.
// detail says how far the download got, so a stalled stream reads differently from a bad image.
static void giveUp(const std::string& url, const char* what, esp_err_t err, const char* detail = "") {
    char why[128];
    snprintf(why, sizeof(why), "%s: %s (0x%x), http %d%s", what, esp_err_to_name(err), (unsigned)err, updateStatus, detail);
    spurt("/update_error", why + std::string(" ") + url);
    Settings::remove("/update");
    Log.println("Update abandoned, restarting");
    delay(200);
    esp_restart();
}

void firmwareUpdate() {
    if (!isBootConfirmed()) {
        Log.println("Firmware update refused: current trial image not yet confirmed good (wait 600 s)");
        Settings::remove("/update");
        delay(200);
        esp_restart();
        return;
    }
    if (!startsWith(updateUrl, "http")) {
        Log.println("Firmware update refused: explicit http(s) URL required in fork build");
        Settings::remove("/update");
        delay(200);
        esp_restart();
        return;
    }
    std::string url = updateUrl;
    autoUpdateAttempts++;
    GUI::Update(UPDATE_STARTED);
    HttpWebServer::UpdateStart();
    Log.printf("Starting firmware update from: %s\n", url.c_str());

    esp_http_client_config_t http = {};
    http.url = url.c_str();
    http.timeout_ms = 12000;
    http.keep_alive_enable = true;
    http.crt_bundle_attach = esp_crt_bundle_attach;
    http.user_agent = userAgent();
    // GitHub redirects release downloads to a signed URL ~900 bytes long; the 512 byte default
    // buffers fail the redirect with "HTTP_CLIENT: Out of buffer".
    http.buffer_size = 2048;
    http.buffer_size_tx = 2048;
    http.event_handler = updateEvent;
    esp_https_ota_config_t ota = {};
    ota.http_config = &http;
    esp_https_ota_handle_t handle = nullptr;
    esp_err_t err = esp_https_ota_begin(&ota, &handle);
    if (err != ESP_OK) {
        Log.printf("Http Update Failed: %s\n", esp_err_to_name(err));
        GUI::Update(UPDATE_COMPLETE);
        HttpWebServer::UpdateEnd();
        giveUp(url, "begin", err);
        return;
    }
    int total = esp_https_ota_get_image_size(handle), lastPct = -1;
    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int pct = total > 0 ? esp_https_ota_get_image_len_read(handle) * 100 / total : 0;
        if (pct / 10 != lastPct / 10) {
            lastPct = pct;
            GUI::Update(pct);
        }
    }
    int readErrno = errno;  // a failed read leaves the socket/TLS error here
    int got = esp_https_ota_get_image_len_read(handle);
    bool ok = err == ESP_OK && esp_https_ota_is_complete_data_received(handle);
    esp_err_t fin = esp_https_ota_finish(handle);
    GUI::Update(UPDATE_COMPLETE);
    HttpWebServer::UpdateEnd();
    if (ok && fin == ESP_OK) {
        Settings::remove("/update");
        Settings::remove("/update_error");
        Log.println("Firmware update completed successfully!");
        Log.println("Update complete, rebooting...");
        delay(200);
        esp_restart();
    }
    Log.printf("Firmware update failed to apply (%s / %s)\n", esp_err_to_name(err), esp_err_to_name(fin));
    char detail[48];
    snprintf(detail, sizeof(detail), ", at %d/%d, errno %d", got, total, err != ESP_OK ? readErrno : 0);
    giveUp(url, "apply", err != ESP_OK ? err : fin, detail);
}

void Setup() {
    if (Settings::exists("/update")) firmwareUpdate();
}

void Loop() {
    auto heap = freeHeap();
    auto maxAlloc = maxAllocHeap();
    bool roomy = heap > UPDATE_CHECK_MIN_FREE_HEAP && maxAlloc > UPDATE_CHECK_MIN_MAX_ALLOC;
    if (arduinoOtaEnabled && roomy) EspOta::Start();
    if (!autoUpdateEnabled) return;
    unsigned long now = millis();
    if (now - lastFirmwareCheck > CHECK_FOR_UPDATES_INTERVAL) {
        lastFirmwareCheck = now;
        if (roomy)
            checkForUpdates();
        else
            Log.printf("Skipping update check: %lu bytes free, largest block %lu\n", static_cast<unsigned long>(heap),
                       static_cast<unsigned long>(maxAlloc));
    }
}

bool SendOnline() {
    return pub((roomsTopic + "/arduino_ota").c_str(), 0, true, arduinoOtaEnabled ? "ON" : "OFF") &&
           pub((roomsTopic + "/auto_update").c_str(), 0, true, autoUpdateEnabled ? "ON" : "OFF") &&
           pub((roomsTopic + "/prerelease").c_str(), 0, true, prerelease ? "ON" : "OFF") &&
           pub((roomsTopic + "/update_error").c_str(), 0, true, Settings::slurp("/update_error").c_str());
}

bool SendDiscovery() {
    return sendSwitchDiscovery("Arduino OTA", EC_CONFIG);
}

void ConnectToWifi(bool updating) {
    autoUpdateEnabled = Settings::checkbox("auto_update", DEFAULT_AUTO_UPDATE, "Automatically update");
    prerelease = Settings::checkbox("prerelease", false, "Include pre-released versions in auto-update");
    arduinoOtaEnabled = Settings::checkbox("arduino_ota", DEFAULT_ARDUINO_OTA, "Arduino OTA Update");
    updateUrl = Settings::string("update", "", "If set will update from this url on next boot");
}

void MarkOtaSuccess() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY)
        esp_ota_mark_app_valid_cancel_rollback();
}

static bool bootConfirmedGood = false;
static bool guardNvsError = false;

bool isBootConfirmed() { return bootConfirmedGood; }
bool hasNvsError() { return guardNvsError; }

static OtaGuardLogic::ResetKind mapResetKind(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_PANIC:
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:
            return OtaGuardLogic::ResetKind::PanicOrWatchdog;
        case ESP_RST_POWERON:
        case ESP_RST_BROWNOUT:
            return OtaGuardLogic::ResetKind::PowerOrBrownout;
        default:
            return OtaGuardLogic::ResetKind::SoftwareOrOther;
    }
}

static uint64_t appShaTag(const esp_app_desc_t& desc) {
    uint64_t tag = 0;
    std::memcpy(&tag, desc.app_elf_sha256, sizeof(tag));
    return tag;
}

// Application-level self-rollback for bootloaders without CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE.
void CheckBootRollback() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_app_desc_t* curDesc = esp_app_get_description();
    if (!running || !curDesc) return;
    uint64_t curSha = appShaTag(*curDesc);
    nvs_handle_t h;
    if (nvs_open("ota_guard", NVS_READWRITE, &h) != ESP_OK) {
        guardNvsError = true;
        return;
    }
    uint64_t goodSha = 0;
    uint64_t trialSha = 0;
    uint8_t fails = 0;
    nvs_get_u64(h, "good_sha", &goodSha);
    nvs_get_u64(h, "trial_sha", &trialSha);
    nvs_get_u8(h, "boot_fails", &fails);

    const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
    esp_app_desc_t otherDesc = {};
    bool otherValid = other && esp_ota_get_partition_description(other, &otherDesc) == ESP_OK;

    OtaGuardLogic::BootInput in{
        curSha, goodSha, trialSha, fails, mapResetKind(esp_reset_reason()),
        otherValid, otherValid ? appShaTag(otherDesc) : 0ULL,
        otherValid && std::strncmp(otherDesc.idf_ver, "v5", 2) == 0,
    };
    auto dec = OtaGuardLogic::evaluateBoot(in);

    if (dec.action == OtaGuardLogic::BootAction::ConfirmedGood) {
        bootConfirmedGood = true;
        if (dec.clearTrialOnConfirmed) {
            nvs_set_u8(h, "boot_fails", 0);
            nvs_set_u64(h, "trial_sha", 0);
            nvs_commit(h);
        }
        nvs_close(h);
        return;
    }
    if (dec.action == OtaGuardLogic::BootAction::RollbackToOther && other) {
        Log.printf("OTA self-rollback: reverting %s -> %s\n", running->label, other->label);
        // Only clear trial counters AFTER esp_ota_set_boot_partition succeeds.
        if (esp_ota_set_boot_partition(other) == ESP_OK) {
            nvs_set_u8(h, "boot_fails", 0);
            nvs_set_u64(h, "trial_sha", 0);
            nvs_commit(h);
            nvs_close(h);
            delay(100);
            esp_restart();
            return;
        }
        Log.println("OTA self-rollback failed: esp_ota_set_boot_partition error");
        guardNvsError = true;
        nvs_close(h);
        return;
    }
    if (dec.action == OtaGuardLogic::BootAction::RollbackBlocked) {
        Log.printf("OTA self-rollback skipped: %s is not a safe target\n", other ? other->label : "none");
    }
    if (nvs_set_u64(h, "trial_sha", dec.nextTrialSha) != ESP_OK ||
        nvs_set_u8(h, "boot_fails", dec.nextFails) != ESP_OK ||
        nvs_commit(h) != ESP_OK) {
        guardNvsError = true;
    }
    nvs_close(h);
}

void ConfirmBootGood() {
    if (bootConfirmedGood) return;
    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_app_desc_t* curDesc = esp_app_get_description();
    if (!running || !curDesc) return;
    uint64_t curSha = appShaTag(*curDesc);
    nvs_handle_t h;
    if (nvs_open("ota_guard", NVS_READWRITE, &h) != ESP_OK) {
        guardNvsError = true;
        return;
    }
    esp_err_t e1 = nvs_set_u64(h, "good_sha", curSha);
    esp_err_t e2 = nvs_set_u64(h, "trial_sha", 0);
    esp_err_t e3 = nvs_set_u8(h, "boot_fails", 0);
    esp_err_t e4 = (e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK) ? nvs_commit(h) : ESP_FAIL;
    uint64_t verifySha = 0;
    esp_err_t e5 = (e4 == ESP_OK) ? nvs_get_u64(h, "good_sha", &verifySha) : ESP_FAIL;
    nvs_close(h);
    if (e5 != ESP_OK || verifySha != curSha) {
        guardNvsError = true;
        Log.println("OTA guard NVS confirm/readback failed; keeping trial=true");
        return;
    }
    guardNvsError = false;
    bootConfirmedGood = true;
    Log.printf("OTA self-rollback guard confirmed partition %s\n", running->label);
}

bool Command(std::string& command, std::string& pay) {
    if (command == "arduino_ota") {
        arduinoOtaEnabled = pay == "ON";
        spurt("/arduino_ota", toStr(arduinoOtaEnabled));
    } else if (command == "auto_update") {
        autoUpdateEnabled = pay == "ON";
        spurt("/auto_update", toStr(autoUpdateEnabled));
    } else if (command == "prerelease") {
        prerelease = pay == "ON";
        spurt("/prerelease", toStr(prerelease));
    } else if (command == "update") {
        if (!isBootConfirmed()) {
            Log.println("OTA command refused: current trial image not yet confirmed good");
            return true;
        }
        if (!startsWith(pay, "http")) {
            Log.println("OTA command ignored: explicit http(s) URL required in fork build");
            Settings::remove("/update");
            return true;
        }
        spurt("/update", pay);
        esp_restart();
    } else
        return false;
    return true;
}
}  // namespace Updater
