#pragma once

#include <Arduino.h>
#include "Config.h"
#include "ApiClient.h"
#include "StorageManager.h"
#include "PendingStateManager.h"
#include "HAL.h"

enum SyncStatus {
    SYNC_IDLE,
    SYNC_CONNECTING_WIFI,
    SYNC_PAIRING,
    SYNC_BOOTSTRAPPING,
    SYNC_UPLOADING_STATES,
    SYNC_FETCHING_MANIFEST,
    SYNC_DOWNLOADING_RESOURCES,
    SYNC_PURGING_OLD,
    SYNC_ATOMIC_COMMITTING,
    SYNC_COMPLETED,
    SYNC_FAILED
};

typedef void (*SyncProgressCallback)(SyncStatus status, int current, int total, const String& detail);

class SyncEngine {
public:
    static SyncEngine& getInstance();

    bool init(const DeviceConfig& config);
    void setConfig(const DeviceConfig& config) { _config = config; }
    bool runSyncCycle(SyncProgressCallback cb = nullptr, bool forceFull = false, bool silentMode = false);
    void forceFullSync() { _currentManifestVersion = ""; }

    SyncStatus getStatus() const { return _currentStatus; }
    String getLastError() const { return _lastError; }
    String getCurrentManifestVersion() const { return _currentManifestVersion; }

private:
    SyncEngine() = default;
    ~SyncEngine() = default;
    SyncEngine(const SyncEngine&) = delete;
    SyncEngine& operator=(const SyncEngine&) = delete;

    DeviceConfig _config;
    SyncStatus _currentStatus = SYNC_IDLE;
    String _lastError;
    String _currentManifestVersion;

    void updateStatus(SyncStatus status, int cur, int total, const String& msg, SyncProgressCallback cb);
    bool loadLocalManifestVersion();
};

