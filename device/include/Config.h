#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <vector>

struct WifiCredential {
    String ssid;
    String password;

    WifiCredential() = default;
    WifiCredential(const String& s, const String& p) : ssid(s), password(p) {}
};

struct DeviceConfig {
    static constexpr size_t MAX_SAVED_WIFI = 10;

    String sync_mode = "DIRECT_RSS";   // "DIRECT_RSS" (Standalone) or "SERVER_SYNC" (LAN Server)
    String wifi_ssid = "PaperFeed-Hotspot";
    String wifi_password = "paperfeed-password";
    std::vector<WifiCredential> wifi_networks;
    String server_url = "http://192.168.1.100:8000";
    String device_uid = "";
    String device_token = "";
    String pairing_code = "PAPERCOLOR-PAIR";
    uint32_t wifi_timeout_ms = 20000;
    uint32_t sync_timeout_ms = 30000;
    uint32_t poll_interval_sec = 1800;
    uint32_t idle_sleep_sec = 180;

    // Scheduled Auto-Sync (background silent wakeup)
    bool auto_sync_enabled = true;
    uint8_t auto_sync_per_day = 2;       // 0=off, 1..4 times/day
    uint8_t auto_sync_start_hour = 7;    // First daily sync hour (0..23, local time)

    static bool isPlaceholderSsid(const String& s) {
        return s.length() == 0 || s == "YOUR_WIFI_SSID";
    }

    std::vector<WifiCredential> getEffectiveWifiList() const {
        std::vector<WifiCredential> list;
        for (const auto& w : wifi_networks) {
            if (!isPlaceholderSsid(w.ssid)) {
                list.push_back(w);
            }
        }
        if (!isPlaceholderSsid(wifi_ssid)) {
            bool exists = false;
            for (const auto& w : list) {
                if (w.ssid == wifi_ssid) {
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                list.insert(list.begin(), WifiCredential(wifi_ssid, wifi_password));
            }
        }
        return list;
    }

    bool hasConfiguredWifi() const {
        return !getEffectiveWifiList().empty();
    }

    void syncLegacyWifiFields() {
        if (!wifi_networks.empty()) {
            wifi_ssid = wifi_networks[0].ssid;
            wifi_password = wifi_networks[0].password;
        } else {
            wifi_ssid = "";
            wifi_password = "";
        }
    }

    void addOrUpdateWifi(const String& ssid, const String& password, bool moveToFront = true) {
        String trimmed = ssid;
        trimmed.trim();
        if (isPlaceholderSsid(trimmed)) return;

        // Ensure existing legacy primary entry is preserved in vector before mutating
        if (wifi_networks.empty() && !isPlaceholderSsid(wifi_ssid) && wifi_ssid != "PaperFeed-Hotspot") {
            wifi_networks.push_back(WifiCredential(wifi_ssid, wifi_password));
        }

        for (auto it = wifi_networks.begin(); it != wifi_networks.end(); ++it) {
            if (it->ssid == trimmed) {
                if (moveToFront) {
                    wifi_networks.erase(it);
                    wifi_networks.insert(wifi_networks.begin(), WifiCredential(trimmed, password));
                } else {
                    it->password = password;
                }
                syncLegacyWifiFields();
                return;
            }
        }

        if (moveToFront) {
            wifi_networks.insert(wifi_networks.begin(), WifiCredential(trimmed, password));
        } else {
            wifi_networks.push_back(WifiCredential(trimmed, password));
        }
        if (wifi_networks.size() > MAX_SAVED_WIFI) {
            wifi_networks.resize(MAX_SAVED_WIFI);
        }
        syncLegacyWifiFields();
    }

    bool removeWifi(const String& ssid) {
        bool removed = false;
        for (auto it = wifi_networks.begin(); it != wifi_networks.end(); ) {
            if (it->ssid == ssid) {
                it = wifi_networks.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
        if (removed || wifi_ssid == ssid) {
            syncLegacyWifiFields();
            removed = true;
        }
        return removed;
    }

    bool promoteWifi(const String& ssid) {
        if (ssid.length() == 0) return false;
        for (size_t i = 0; i < wifi_networks.size(); i++) {
            if (wifi_networks[i].ssid == ssid) {
                if (i == 0) return false;
                WifiCredential cred = wifi_networks[i];
                wifi_networks.erase(wifi_networks.begin() + i);
                wifi_networks.insert(wifi_networks.begin(), cred);
                syncLegacyWifiFields();
                return true;
            }
        }
        return false;
    }

    String toJson() const {
        JsonDocument doc;
        doc["sync_mode"] = sync_mode;
        doc["wifi_ssid"] = wifi_ssid;
        doc["wifi_password"] = wifi_password;

        JsonArray wifiArr = doc["wifi_networks"].to<JsonArray>();
        auto list = getEffectiveWifiList();
        for (const auto& w : list) {
            JsonObject o = wifiArr.add<JsonObject>();
            o["ssid"] = w.ssid;
            o["password"] = w.password;
        }

        doc["server_url"] = server_url;
        doc["device_uid"] = device_uid;
        doc["device_token"] = device_token;
        doc["pairing_code"] = pairing_code;
        doc["wifi_timeout_ms"] = wifi_timeout_ms;
        doc["sync_timeout_ms"] = sync_timeout_ms;
        doc["poll_interval_sec"] = poll_interval_sec;
        doc["idle_sleep_sec"] = idle_sleep_sec;

        doc["auto_sync_enabled"] = auto_sync_enabled;
        doc["auto_sync_per_day"] = auto_sync_per_day;
        doc["auto_sync_start_hour"] = auto_sync_start_hour;

        String out;
        serializeJson(doc, out);
        return out;
    }

    bool fromJson(const String& jsonStr) {
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, jsonStr);
        if (err) return false;

        if (doc["sync_mode"].is<const char*>()) sync_mode = doc["sync_mode"].as<String>();
        if (doc["wifi_ssid"].is<const char*>()) wifi_ssid = doc["wifi_ssid"].as<String>();
        if (doc["wifi_password"].is<const char*>()) wifi_password = doc["wifi_password"].as<String>();

        wifi_networks.clear();
        if (doc["wifi_networks"].is<JsonArray>()) {
            JsonArray arr = doc["wifi_networks"].as<JsonArray>();
            for (JsonObject o : arr) {
                String s = o["ssid"] | "";
                String p = o["password"] | "";
                s.trim();
                if (!isPlaceholderSsid(s)) {
                    bool dup = false;
                    for (const auto& ex : wifi_networks) {
                        if (ex.ssid == s) { dup = true; break; }
                    }
                    if (!dup && wifi_networks.size() < MAX_SAVED_WIFI) {
                        wifi_networks.push_back(WifiCredential(s, p));
                    }
                }
            }
        }
        // Backward compatibility: migrate legacy single wifi_ssid/wifi_password if not in wifi_networks
        if (!isPlaceholderSsid(wifi_ssid)) {
            bool exists = false;
            for (const auto& w : wifi_networks) {
                if (w.ssid == wifi_ssid) { exists = true; break; }
            }
            if (!exists && wifi_networks.size() < MAX_SAVED_WIFI) {
                wifi_networks.insert(wifi_networks.begin(), WifiCredential(wifi_ssid, wifi_password));
            }
        }
        if (!wifi_networks.empty()) {
            syncLegacyWifiFields();
        }

        if (doc["server_url"].is<const char*>()) server_url = doc["server_url"].as<String>();
        if (doc["device_uid"].is<const char*>()) device_uid = doc["device_uid"].as<String>();
        if (doc["device_token"].is<const char*>()) device_token = doc["device_token"].as<String>();
        if (doc["pairing_code"].is<const char*>()) pairing_code = doc["pairing_code"].as<String>();
        if (doc["wifi_timeout_ms"].is<uint32_t>()) wifi_timeout_ms = doc["wifi_timeout_ms"].as<uint32_t>();
        if (doc["sync_timeout_ms"].is<uint32_t>()) sync_timeout_ms = doc["sync_timeout_ms"].as<uint32_t>();
        if (doc["poll_interval_sec"].is<uint32_t>()) poll_interval_sec = doc["poll_interval_sec"].as<uint32_t>();
        if (doc["idle_sleep_sec"].is<uint32_t>()) idle_sleep_sec = doc["idle_sleep_sec"].as<uint32_t>();

        if (doc["auto_sync_enabled"].is<bool>()) auto_sync_enabled = doc["auto_sync_enabled"].as<bool>();
        if (doc["auto_sync_per_day"].is<int>()) {
            int v = doc["auto_sync_per_day"].as<int>();
            if (v < 0) v = 0;
            if (v > 4) v = 4;
            auto_sync_per_day = (uint8_t)v;
        }
        if (doc["auto_sync_start_hour"].is<int>()) {
            int h = doc["auto_sync_start_hour"].as<int>();
            if (h < 0) h = 0;
            if (h > 23) h = 23;
            auto_sync_start_hour = (uint8_t)h;
        }

        return true;
    }
};
