#include <wifi_manager.h>

#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 1, 0)
#define PROV_SCHEME_BLE NETWORK_PROV_SCHEME_BLE
#define PROV_SCHEME_HANDLER NETWORK_PROV_SCHEME_HANDLER_FREE_BTDM
#define PROV_SECURITY NETWORK_PROV_SECURITY_1
#else
#define PROV_SCHEME_BLE WIFI_PROV_SCHEME_BLE
#define PROV_SCHEME_HANDLER WIFI_PROV_SCHEME_HANDLER_FREE_BTDM
#define PROV_SECURITY WIFI_PROV_SECURITY_1
#endif

#define PROV_POP "abcd1234" // change this before handing out a board
#define SERVICE_NAME_PREFIX "PROV_"

static char serviceName[16];
static volatile bool provActive = false;
static volatile bool staConnected = false;

static void onWiFiEvent(arduino_event_t *event) {
    switch (event->event_id) {
    case ARDUINO_EVENT_PROV_START:
        provActive = true;
        Serial.println("Provisioning started");
        WiFiProv.printQR(serviceName, PROV_POP, "ble");
        break;
    case ARDUINO_EVENT_PROV_CRED_RECV:
        Serial.print("Credentials received for SSID: ");
        Serial.println((const char *)event->event_info.prov_cred_recv.ssid);
        break;
    case ARDUINO_EVENT_PROV_CRED_FAIL:
        Serial.println("Provisioning failed, wrong password or AP not found");
        break;
    case ARDUINO_EVENT_PROV_CRED_SUCCESS:
        Serial.println("Provisioning successful");
        break;
    case ARDUINO_EVENT_PROV_END:
        provActive = false;
        break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        staConnected = true;
        Serial.print("WiFi connected, IP: ");
        Serial.println(WiFi.localIP());
        break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        staConnected = false;
        break;
    default:
        break;
    }
}

void wifi_init(bool forceReprovision) {
    Serial.printf("Arduino core %d.%d.%d, security level %d\n", ESP_ARDUINO_VERSION_MAJOR,
         ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH, (int)PROV_SECURITY);

    uint32_t suffix = (uint32_t)(ESP.getEfuseMac() >> 24) & 0xFFFFFF;
    snprintf(serviceName, sizeof(serviceName), "%s%06lX", SERVICE_NAME_PREFIX, (unsigned long)suffix);

    // Flag set by the menu; cleared before use so a crash can't cause a reprovision loop
    Preferences p;
    p.begin(WIFI_NVS_NS, false);
    bool forced = forceReprovision || p.getBool(WIFI_FORCE_KEY, false);
    p.remove(WIFI_FORCE_KEY);
    p.end();

    WiFi.onEvent(onWiFiEvent);
    WiFiProv.beginProvision(PROV_SCHEME_BLE, PROV_SCHEME_HANDLER, PROV_SECURITY, PROV_POP,
        serviceName, nullptr, nullptr, forced);
}

void wifi_requestReprovision() {
    Preferences p;
    p.begin(WIFI_NVS_NS, false);
    p.putBool(WIFI_FORCE_KEY, true);
    p.end();
    delay(100);
    ESP.restart();
}

const char *wifi_getPop() { return PROV_POP; }
bool wifi_isConnected() { return staConnected; }
bool wifi_isProvisioning() { return provActive; }
const char *wifi_getServiceName() { return serviceName; }