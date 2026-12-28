#pragma once

#include <Arduino.h>
#include <FS.h>
#include <WebServer.h>
#include <DNSServer.h>
#include "Config.h"

class WebPortal {
public:
    static WebPortal& getInstance();

    // Start SoftAP, Captive Portal DNS, and embedded HTTP server
    bool start(const DeviceConfig& config);

    // Stop HTTP server, DNS, and disable SoftAP
    void stop();

    // Pump events inside main loop
    void handleClient();

    bool isRunning() const { return _running; }
    String getApSSID() const { return _apSSID; }
    String getApIP() const { return _apIP; }
    int getConnectedClients() const;

    bool shouldTriggerSyncOnExit() const { return _triggerSyncOnExit; }
    void clearSyncTrigger() { _triggerSyncOnExit = false; }

private:
    WebPortal();
    ~WebPortal();
    WebPortal(const WebPortal&) = delete;
    WebPortal& operator=(const WebPortal&) = delete;

    void setupRoutes();
    void handleRoot();
    void handleCaptivePortal();
    void handleNotFound();

    // API Handlers
    void handleApiGetFeeds();
    void handleApiSaveFeeds();
    void handleApiAddFeed();
    void handleApiDeleteFeed();
    void handleApiResetFeeds();

    void handleApiGetConfig();
    void handleApiSaveConfig();
    void handleApiWifiScan();
    void handleApiWifiAdd();
    void handleApiWifiDelete();

    void handleApiGetBooks();
    void handleApiDeleteBook();
    void handleBookUpload();

    void handleApiGetPhotos();
    void handleApiDeletePhoto();
    void handleApiSelectPhoto();
    void handlePhotoUpload();

    void handleApiGetStatus();
    void handleApiClearArticles();
    void handleApiTriggerSync();

    bool _running = false;
    String _apSSID = "PaperFeed-Portal";
    String _apIP = "192.168.4.1";
    bool _triggerSyncOnExit = false;

    WebServer _server;
    DNSServer _dnsServer;
    File _uploadFile;
};
