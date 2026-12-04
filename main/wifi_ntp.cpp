#include "wifi_ntp.hpp"
#include "rtc.hpp"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include <stdlib.h>
#include "esp_http_client.h"
#include "wifi_portal.hpp"

extern "C"
{
#include "rx8025t.h"
}

#include "i2c_gatekeeper.h"

// Deklaracja Twojej istniejącej funkcji z main.cpp
extern void sync_internal_rtc_with_rx8025t(void);
extern volatile bool ntp_read;
extern volatile bool temp_read;

static const char *TAG = "WIFI_NTP";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

static EventGroupHandle_t s_wifi_event_group = NULL;
static bool s_wifi_stack_initialized = false;
static volatile bool s_sync_in_progress = false;
static volatile bool s_weather_in_progress = false;

extern "C"
{
#include "esp_hosted.h"
#undef MINIZ_NO_ARCHIVE_APIS
#include "miniz.h"
}

extern const uint8_t c6_fw_zip_start[] asm("_binary_c6_fw_zip_start");
extern const uint8_t c6_fw_zip_end[] asm("_binary_c6_fw_zip_end");

// Statyczny bufor 1.5 MB w PSRAM (zero fragmentacji sterty)
static uint8_t *s_c6_uncomp_buf = NULL;
static const size_t C6_UNCOMP_BUF_SIZE = 1536 * 1024;

bool is_weather_fetch_running(void)
{
    return s_weather_in_progress;
}

static int s_retry_num = 0;
static const int MAX_RETRY = 5;

static void print_sram_debug(const char *etap)
{
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t min_free_internal = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    printf("[SRAM - %s] Wolne teraz: %u KB | Minimum w historii: %u KB\n",
           etap, free_internal / 1024, min_free_internal / 1024);
}

bool is_ntp_sync_running(void)
{
    return s_sync_in_progress;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START)
    {
        esp_wifi_connect();
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        if (s_retry_num < MAX_RETRY)
        {
            s_retry_num++;
            ESP_LOGW(TAG, "Ponawiam polaczenie z Wi-Fi (%d/%d)...", s_retry_num, MAX_RETRY);
            esp_wifi_connect();
        }
        else
        {
            if (s_wifi_event_group != NULL)
            {
                xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
            }
        }
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        uint8_t mac[6] = {0};
        esp_wifi_get_mac(WIFI_IF_STA, mac);

        ESP_LOGI(TAG, "=== DANE SIECIOWE ESP32-C6 ===");
        ESP_LOGI(TAG, "Adres MAC : %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        ESP_LOGI(TAG, "Adres IP  : " IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "Maska     : " IPSTR, IP2STR(&event->ip_info.netmask));
        ESP_LOGI(TAG, "Brama GW  : " IPSTR, IP2STR(&event->ip_info.gw));

        s_retry_num = 0;
        if (s_wifi_event_group != NULL)
        {
            xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        }
    }
}
static volatile bool s_sntp_synced = false;
static void time_sync_notification_cb(struct timeval *tv)
{
    s_sntp_synced = true;
}

void vTaskNtpSyncWorker(void *pvParameters)
{
    print_sram_debug("START ZADANIA NTP");
    ESP_LOGI(TAG, "Start zadania synchronizacji NTP na rdzeniu %d", xPortGetCoreID());

    char ssid[64] = {0};
    char pass[64] = {0};

    // 1. Odczyt danych sieciowych z SPIFFS (Twoja funkcja z RTC.CPP)
    if (!load_wifi_credentials_from_SPIFFS(ssid, sizeof(ssid), pass, sizeof(pass)))
    {
        ESP_LOGE(TAG, "Brak pliku /spiffs/prefs.ini lub bledne dane! Przerywam bezpiecznie.");
        s_sync_in_progress = false;
        vTaskDelete(NULL);
        return;
    }

    if (!ensure_wifi_stack_initialized())
    {
        s_sync_in_progress = false;
        vTaskDelete(NULL);
        return;
    }

    s_wifi_event_group = xEventGroupCreate();
    s_retry_num = 0;

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, &instance_any_id);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, &instance_got_ip);

    wifi_config_t wifi_config = {};
    strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, pass, sizeof(wifi_config.sta.password));
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (esp_wifi_start() == ESP_OK)
    {
        print_sram_debug("PO ESP_WIFI_START");

        // Czekamy maksymalnie 15 sekund na połączenie lub błąd
        EventBits_t bits = xEventGroupWaitBits(
            s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            pdMS_TO_TICKS(15000));

        if (bits & WIFI_CONNECTED_BIT)
        {
            ESP_LOGI(TAG, "Polaczono z Wi-Fi! Pobieram czas z NTP...");
            /********************************* */
            esp_wifi_set_ps(WIFI_PS_NONE);

            const char *ntp_servers[5] = {
                "tempus1.gum.gov.pl",
                "time.google.com",
                "time.cloudflare.com",
                "pool.ntp.org",
                "europe.pool.ntp.org"};

            s_sntp_synced = false;
            // sntp_set_time_sync_notification_cb(time_sync_notification_cb);

            for (int attempt = 0; attempt < 5 && !s_sntp_synced; attempt++)
            {
                ESP_LOGI(TAG, "Proba NTP %d/5 -> serwer: %s", attempt + 1, ntp_servers[attempt]);

                if (esp_sntp_enabled())
                {
                    esp_sntp_stop();
                }

                esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
                esp_sntp_setservername(0, ntp_servers[attempt]);
                sntp_set_time_sync_notification_cb(time_sync_notification_cb);
                esp_sntp_init();

                int sntp_wait = 0;
                while (!s_sntp_synced && sntp_wait < 25)
                {
                    vTaskDelay(pdMS_TO_TICKS(200));
                    sntp_wait++;
                }

                if (!s_sntp_synced)
                {
                    ESP_LOGW(TAG, "Brak odpowiedzi z %s (timeout 3s), przelaczam serwer...", ntp_servers[attempt]);
                }
            }

            if (esp_sntp_enabled())
            {
                esp_sntp_stop();
            }
            /****************************************************************** */
            if (s_sntp_synced)
            {

                time_t now = 0;
                struct tm timeinfo = {};
                time(&now);
                localtime_r(&now, &timeinfo);
                // Zapisujemy pobrany czas do fizycznego zegara RX8025T
                rx8025t_time_t rtc_time;
                rtc_time.second = timeinfo.tm_sec;
                rtc_time.minute = timeinfo.tm_min;
                rtc_time.hour = timeinfo.tm_hour;
                rtc_time.day = timeinfo.tm_mday;
                rtc_time.month = timeinfo.tm_mon + 1;
                rtc_time.year = timeinfo.tm_year + 1900;
                rtc_time.weekday = timeinfo.tm_wday;

                esp_err_t set_res = gk_rtc_set_time(&rtc_time);

                if (set_res == ESP_OK)

                {
                    sync_internal_rtc_with_rx8025t();
                    ntp_read = true;
                    ESP_LOGI(TAG, "SUKCES NTP! Zapisano do RX8025T: %04d-%02d-%02d %02d:%02d:%02d",
                             rtc_time.year, rtc_time.month, rtc_time.day,
                             rtc_time.hour, rtc_time.minute, rtc_time.second);
                }
                else
                {
                    // ESP_LOGE(TAG, "Blad zapisu czasu NTP do RX8025T!");
                    ESP_LOGE(TAG, "Blad zapisu czasu NTP do RX8025T! set_res=%s", esp_err_to_name(set_res));
                }
            }
            else
            {
                ESP_LOGW(TAG, "Timeout serwera NTP (brak odpowiedzi w 10s). Zegarek pracuje dalej na RX8025T.");
            }
        }
        else
        {
            ESP_LOGW(TAG, "Nie udalo sie polaczyc z Wi-Fi w 15s. Zamykam bezpiecznie bez crasha.");
        }
    }

    // Bezpieczne sprzątanie przed zakończeniem zadania:
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, instance_got_ip);
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id);

    esp_wifi_disconnect();
    esp_wifi_stop();

    if (s_wifi_event_group != NULL)
    {
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
    }

    print_sram_debug("PO ZAMKNIECIU WIFI");
    ESP_LOGI(TAG, "Zadanie NTP zakonczone czysto. Radio Wi-Fi wylaczone.");
    s_sync_in_progress = false;
    vTaskDelete(NULL);
}

void start_ntp_sync_task_async(void)
{
    if (s_sync_in_progress || s_weather_in_progress || is_wifi_portal_active())
    {
        ESP_LOGW(TAG, "Radio Wi-Fi zajete (NTP / Pogoda / Portal) - pomijam NTP.");
        return;
    }

    if (s_sync_in_progress)
    {
        ESP_LOGW(TAG, "Synchronizacja NTP juz trwa - ignoruje kolejne wywolanie.");
        return;
    }
    ntp_read = false;
    s_sync_in_progress = true;
    BaseType_t res = xTaskCreatePinnedToCore(
        vTaskNtpSyncWorker,
        "NtpSyncTask",
        6144,
        NULL,
        3,
        NULL,
        1);

    if (res != pdPASS)
    {
        ESP_LOGE(TAG, "Nie udalo sie utworzyc zadania NtpSyncTask!");
        s_sync_in_progress = false;
    }
}

bool ensure_wifi_stack_initialized(void)
{
    // strcpy(ssid, "BAD_SSID");
    // 2. Jednorazowa inicjalizacja stosu sieciowego (nigdy nie powtarzana przy kolejnych próbach!)
    if (!s_wifi_stack_initialized)
    {
        esp_err_t err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        {
            ESP_LOGE(TAG, "Blad esp_netif_init: %s", esp_err_to_name(err));
            return false;
        }

        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        {
            ESP_LOGE(TAG, "Blad event_loop: %s", esp_err_to_name(err));
            return false;
        }

        esp_netif_create_default_wifi_sta();

        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        err = esp_wifi_init(&cfg);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "Blad esp_wifi_init: %s", esp_err_to_name(err));
            return false;
        }
        // auto_upgrade_c6_if_needed(); // it's done dont need update C6

        s_wifi_stack_initialized = true;
    }
    return true;
}

static char s_weather_rx_buf[1024];
static int s_weather_rx_len = 0;

#include "nvs_flash.h"
#include "nvs.h"

const LocationPreset LOCATIONS[3] = {
    //                   setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    {"BYDGOSZCZ", 53.1200f, 18.0100f, "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"LONDYN", 51.5074f, -0.1278f, "GMT0BST,M3.5.0/1,M10.5.0"},
    {"PAKISTAN", 33.6844f, 73.0479f, "PKT-5"}};

// Domyślne wartości w RAM (0 = Bydgoszcz)
volatile uint8_t g_weather_loc_idx = 0;
volatile uint8_t g_tz_loc_idx = 0;

void apply_timezone_by_idx(uint8_t idx)
{
    if (idx > 2)
        idx = 0;
    setenv("TZ", LOCATIONS[idx].tz, 1);
    tzset();
    ESP_LOGI(TAG, "Ustawiono strefe czasowa: %s (%s)", LOCATIONS[idx].name, LOCATIONS[idx].tz);
}

void load_location_prefs_from_NVS(void)
{
    nvs_handle_t h;
    uint8_t w_idx = 0, t_idx = 0;
    if (nvs_open("storage", NVS_READONLY, &h) == ESP_OK)
    {
        if (nvs_get_u8(h, "w_loc", &w_idx) == ESP_OK && w_idx < 3)
            g_weather_loc_idx = w_idx;
        if (nvs_get_u8(h, "tz_loc", &t_idx) == ESP_OK && t_idx < 3)
            g_tz_loc_idx = t_idx;
        nvs_close(h);
    }
    apply_timezone_by_idx(g_tz_loc_idx);
}

void save_location_prefs_to_NVS(uint8_t weather_idx, uint8_t tz_idx)
{
    if (weather_idx > 2)
        weather_idx = 0;
    if (tz_idx > 2)
        tz_idx = 0;
    g_weather_loc_idx = weather_idx;
    g_tz_loc_idx = tz_idx;

    nvs_handle_t h;
    if (nvs_open("storage", NVS_READWRITE, &h) == ESP_OK)
    {
        uint8_t old_w = 255, old_tz = 255;
        bool dirty = false;

        if (nvs_get_u8(h, "w_loc", &old_w) != ESP_OK || old_w != weather_idx)
        {
            nvs_set_u8(h, "w_loc", weather_idx);
            dirty = true;
            FILE *f = fopen("/spiffs/weather.ini", "w");
            if (f != NULL)
            {
                fprintf(f, "lat=%.4f\nlon=%.4f\n", LOCATIONS[weather_idx].lat, LOCATIONS[weather_idx].lon);
                fclose(f);
            }
        }
        if (nvs_get_u8(h, "tz_loc", &old_tz) != ESP_OK || old_tz != tz_idx)
        {
            nvs_set_u8(h, "tz_loc", tz_idx);
            dirty = true;
        }
        if (dirty)
            nvs_commit(h);
        nvs_close(h);
    }
}

// Zastąp dotychczasową funkcję load_weather_coords_from_spiffs tą wersją (czyta prosto z RAM):
static void load_weather_coords_from_spiffs(float *lat, float *lon)
{
    uint8_t idx = (g_weather_loc_idx < 3) ? g_weather_loc_idx : 0;
    *lat = LOCATIONS[idx].lat;
    *lon = LOCATIONS[idx].lon;
    ESP_LOGI(TAG, "Pogoda dla [%s]: lat=%.4f, lon=%.4f", LOCATIONS[idx].name, *lat, *lon);
}

static esp_err_t weather_http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0)
    {
        int space_left = (int)sizeof(s_weather_rx_buf) - 1 - s_weather_rx_len;
        if (space_left > 0)
        {
            int to_copy = (evt->data_len < space_left) ? evt->data_len : space_left;
            memcpy(s_weather_rx_buf + s_weather_rx_len, evt->data, to_copy);
            s_weather_rx_len += to_copy;
            s_weather_rx_buf[s_weather_rx_len] = '\0';
        }
    }
    return ESP_OK;
}
// Tutaj zastąp HOST_API nazwą serwera Open-Meteo (api . open-meteo . com bez spacji)
static const char *WEATHER_HOST = "api.open-meteo.com";

bool fetch_weather_temperature(float *out_temp)
{
    temp_read = false;
    if (out_temp == NULL)
        return false;

    if (s_sync_in_progress || s_weather_in_progress || is_wifi_portal_active())
    {
        ESP_LOGW(TAG, "Radio Wi-Fi zajete - pomijam pobieranie pogody.");
        return false;
    }

    char ssid[33] = {0};
    char pass[65] = {0};
    if (!load_wifi_credentials_from_SPIFFS(ssid, sizeof(ssid), pass, sizeof(pass)))
    {
        ESP_LOGW(TAG, "Brak danych Wi-Fi w SPIFFS dla pogody.");
        return false;
    }

    s_weather_in_progress = true;
    bool ok = false;

    float lat = 53.12f;
    float lon = 18.01f;
    load_weather_coords_from_spiffs(&lat, &lon);

    if (!ensure_wifi_stack_initialized())
    {
        s_weather_in_progress = false;
        return false;
    }

    if (s_wifi_event_group != NULL)
    {
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
    }
    s_wifi_event_group = xEventGroupCreate();
    s_retry_num = 0;

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, &instance_any_id);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, &instance_got_ip);

    wifi_config_t wifi_config = {};
    // snprintf((char *)wifi_config.sta.ssid, sizeof(wifi_config.sta.ssid), "%s", ssid);
    // snprintf((char *)wifi_config.sta.password, sizeof(wifi_config.sta.password), "%s", pass);
    strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, pass, sizeof(wifi_config.sta.password));

    // strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    // strncpy((char *)wifi_config.sta.password, pass, sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = (strlen(pass) > 0) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    esp_wifi_start();
    esp_wifi_connect();

    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(15000));

    if (bits & WIFI_CONNECTED_BIT)
    {
        char path_buf[160];
        snprintf(path_buf, sizeof(path_buf),
                 "/v1/forecast?latitude=%.4f&longitude=%.4f&current_weather=true",
                 lat, lon);

        s_weather_rx_len = 0;
        s_weather_rx_buf[0] = '\0';

        esp_http_client_config_t cfg = {};
        cfg.host = WEATHER_HOST;
        cfg.path = path_buf;
        cfg.transport_type = HTTP_TRANSPORT_OVER_TCP;
        cfg.timeout_ms = 8000;
        cfg.event_handler = weather_http_event_handler;

        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        if (client != NULL)
        {
            if (esp_http_client_perform(client) == ESP_OK &&
                esp_http_client_get_status_code(client) == 200)
            {
                const char *cw = strstr(s_weather_rx_buf, "\"current_weather\"");
                if (cw != NULL)
                {
                    const char *tp = strstr(cw, "\"temperature\":");
                    if (tp != NULL)
                    {
                        char *end_ptr = NULL;
                        float parsed_val = strtof(tp + 14, &end_ptr);

                        if (end_ptr != (tp + 14) && parsed_val > -60.0f && parsed_val < 65.0f)
                        {
                            *out_temp = parsed_val;
                            temp_read = true;
                            ok = true;
                            ESP_LOGI(TAG, "Pobrano poprawna temperature: %.1f C", *out_temp);
                        }
                    }
                }
            }

            esp_http_client_cleanup(client);
        }
    }

    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id);
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, instance_got_ip);
    esp_wifi_disconnect();
    esp_wifi_stop();

    if (s_wifi_event_group != NULL)
    {
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
    }

    s_weather_in_progress = false;
    return ok;
}

#include "wifi_ntp.hpp"

#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "miniz.h"

extern "C"
{
#include "esp_hosted.h"
}

// Symbole linkera dla osadzonego pliku main/c6_fw.zip (EMBED_FILES)
extern const uint8_t c6_fw_zip_start[] asm("_binary_c6_fw_zip_start");
extern const uint8_t c6_fw_zip_end[] asm("_binary_c6_fw_zip_end");

// Pomocnicze odczyty Little-Endian bez ryzyka naruszenia wyrownania pamieci
static inline uint16_t read_le16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8);
}

static inline uint32_t read_le32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Dekompresuje wpis z archiwum ZIP w pamieci do s_c6_uncomp_buf
static bool extract_zip_entry_to_psram(const char *target_name, size_t *out_size)
{
    if (!target_name || !out_size)
    {
        return false;
    }

    const uint8_t *ptr = c6_fw_zip_start;
    const uint8_t *end = c6_fw_zip_end;
    const size_t target_len = strlen(target_name);

    // Sygnatura lokalnego naglowka pliku w ZIP: PK\x03\x04 (0x04034b50)
    const uint32_t ZIP_LOCAL_FILE_HEADER_SIG = 0x04034b50U;
    const size_t ZIP_LOCAL_HEADER_SIZE = 30;

    while (ptr + ZIP_LOCAL_HEADER_SIZE <= end)
    {
        uint32_t sig = read_le32(ptr);
        if (sig != ZIP_LOCAL_FILE_HEADER_SIG)
        {
            // Koniec lokalnych naglowkow (np. poczatek Central Directory 0x02014b50)
            break;
        }

        uint16_t flags = read_le16(ptr + 6);
        uint16_t method = read_le16(ptr + 8);
        uint32_t comp_size = read_le32(ptr + 18);
        uint32_t uncomp_size = read_le32(ptr + 22);
        uint16_t fname_len = read_le16(ptr + 26);
        uint16_t extra_len = read_le16(ptr + 28);

        const uint8_t *fname_ptr = ptr + ZIP_LOCAL_HEADER_SIZE;
        const uint8_t *data_ptr = fname_ptr + fname_len + extra_len;

        if (data_ptr > end)
        {
            ESP_LOGE(TAG, "Uszkodzony naglowek ZIP (poza zakresem pamieci)");
            return false;
        }

        // Bit 3 flagi oznacza Data Descriptor po danych (rozmiary w naglowku moga byc 0)
        if ((flags & 0x0008U) != 0 && comp_size == 0)
        {
            ESP_LOGE(TAG, "Wpis ZIP z Data Descriptor nie jest obslugiwany");
            return false;
        }

        if (data_ptr + comp_size > end)
        {
            ESP_LOGE(TAG, "Dane wpisu ZIP wykraczaja poza koniec archiwum");
            return false;
        }

        bool name_matches = (fname_len == target_len) &&
                            (memcmp(fname_ptr, target_name, target_len) == 0);

        if (name_matches)
        {
            if (uncomp_size == 0 || uncomp_size > C6_UNCOMP_BUF_SIZE)
            {
                ESP_LOGE(TAG, "Nieprawidlowy rozmiar rozpakowanego pliku: %lu B (max: %u B)",
                         static_cast<unsigned long>(uncomp_size),
                         static_cast<unsigned int>(C6_UNCOMP_BUF_SIZE));
                return false;
            }

            if (method == 0)
            {
                // Metoda 0: Store (bez kompresji)
                if (comp_size != uncomp_size)
                {
                    ESP_LOGE(TAG, "Niezgodny rozmiar dla metody Store");
                    return false;
                }
                memcpy(s_c6_uncomp_buf, data_ptr, uncomp_size);
                *out_size = uncomp_size;
                ESP_LOGI(TAG, "Skopiowano %s (Store): %u B", target_name, static_cast<unsigned int>(*out_size));
                return true;
            }
            else if (method == 8)
            {
                // Metoda 8: Deflate (czysty strumien deflate bez naglowka zlib -> brak TINFL_FLAG_PARSE_ZLIB_HEADER)
                size_t res = tinfl_decompress_mem_to_mem(
                    s_c6_uncomp_buf,
                    C6_UNCOMP_BUF_SIZE,
                    data_ptr,
                    comp_size,
                    TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);

                if (res == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || res != uncomp_size)
                {
                    ESP_LOGE(TAG, "Blad dekompresji Deflate dla %s (wynik=%u, oczekiwano=%lu)",
                             target_name,
                             static_cast<unsigned int>(res),
                             static_cast<unsigned long>(uncomp_size));
                    return false;
                }

                *out_size = res;
                ESP_LOGI(TAG, "Rozpakowano %s (Deflate): %u B", target_name, static_cast<unsigned int>(*out_size));
                return true;
            }
            else
            {
                ESP_LOGE(TAG, "Nieobslugiwana metoda kompresji ZIP: %u", static_cast<unsigned int>(method));
                return false;
            }
        }

        // Przejdz do kolejnego wpisu w archiwum
        ptr = data_ptr + comp_size;
    }

    ESP_LOGE(TAG, "Nie znaleziono pliku %s w osadzonym archiwum c6_fw.zip", target_name);
    return false;
}

bool c6_get_fw_version_info(char *ver_str_out, size_t max_len, bool *is_v3_or_newer)
{
    if (is_v3_or_newer)
    {
        *is_v3_or_newer = false;
    }

    esp_hosted_coprocessor_fwver_t ver = {};
    esp_err_t err = esp_hosted_get_coprocessor_fwversion(&ver);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "Nie udalo sie odczytac wersji FW C6 (err=0x%x)", static_cast<unsigned int>(err));
        if (ver_str_out && max_len > 0)
        {
            snprintf(ver_str_out, max_len, "UNKNOWN (0x%x)", static_cast<unsigned int>(err));
        }
        return false;
    }

    if (is_v3_or_newer)
    {
        *is_v3_or_newer = (ver.major1 >= 3);
    }

    if (ver_str_out && max_len > 0)
    {
        if (ver.major1 >= 3)
        {
            snprintf(ver_str_out, max_len, "%lu.%lu.%lu",
                     static_cast<unsigned long>(ver.major1),
                     static_cast<unsigned long>(ver.minor1),
                     static_cast<unsigned long>(ver.patch1));
        }
        else
        {
            snprintf(ver_str_out, max_len, "%lu.%lu.%lu (LEGACY)",
                     static_cast<unsigned long>(ver.major1),
                     static_cast<unsigned long>(ver.minor1),
                     static_cast<unsigned long>(ver.patch1));
        }
    }

    ESP_LOGI(TAG, "Wykryta wersja C6 FW: %lu.%lu.%lu",
             static_cast<unsigned long>(ver.major1),
             static_cast<unsigned long>(ver.minor1),
             static_cast<unsigned long>(ver.patch1));
    return true;
}
typedef struct
{
    const char *entry_name;
    void (*cb)(int, const char *);
    bool result;
    volatile bool done;
} c6_flash_task_ctx_t;

bool c6_flash_impl(const char *zip_entry_name, void (*progress_cb)(int percent, const char *status_text))
{
    auto report = [&](int pct, const char *msg)
    {
        if (progress_cb)
        {
            progress_cb(pct, msg);
        }
    };

    if (!zip_entry_name || zip_entry_name[0] == '\0')
    {
        report(0, "Invalid firmware name");
        return false;
    }
    if (s_c6_uncomp_buf == NULL)
    {
        s_c6_uncomp_buf = (uint8_t *)heap_caps_aligned_alloc(64, C6_UNCOMP_BUF_SIZE, MALLOC_CAP_SPIRAM);
        if (s_c6_uncomp_buf == NULL)
        {
            report(0, "PSRAM alloc failed!");
            return false;
        }
    }

    report(0, "Unpacking firmware...");
    size_t fw_size = 0;
    if (!extract_zip_entry_to_psram(zip_entry_name, &fw_size))
    {
        report(0, "ZIP unpack failed!");
        return false;
    }

    report(5, "Starting C6 OTA...");
    esp_err_t err = esp_hosted_slave_ota_begin();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_hosted_slave_ota_begin nie powiodlo sie: 0x%x", static_cast<unsigned int>(err));
        report(0, "OTA begin failed!");
        return false;
    }

    const size_t CHUNK_SIZE = 1024;
    size_t offset = 0;
    int last_reported_pct = -1;

    while (offset < fw_size)
    {
        size_t to_write = fw_size - offset;
        if (to_write > CHUNK_SIZE)
        {
            to_write = CHUNK_SIZE;
        }

        err = esp_hosted_slave_ota_write(const_cast<uint8_t *>(s_c6_uncomp_buf + offset), to_write);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "esp_hosted_slave_ota_write blad na offsecie %u: 0x%x",
                     static_cast<unsigned int>(offset),
                     static_cast<unsigned int>(err));
            report(0, "OTA write error!");
            return false;
        }

        offset += to_write;

        // Skalujemy postep zapisu w zakresie 5%..95%
        int pct = 5 + static_cast<int>((static_cast<uint64_t>(offset) * 90ULL) / static_cast<uint64_t>(fw_size));
        if (pct != last_reported_pct)
        {
            last_reported_pct = pct;
            report(pct, "Flashing ESP32-C6...");
        }
    }

    report(96, "Verifying image...");
    err = esp_hosted_slave_ota_end();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_hosted_slave_ota_end nie powiodlo sie: 0x%x", static_cast<unsigned int>(err));
        report(0, "OTA end failed!");
        return false;
    }

    report(98, "Activating C6 FW...");
    err = esp_hosted_slave_ota_activate();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "esp_hosted_slave_ota_activate nie powiodlo sie: 0x%x", static_cast<unsigned int>(err));
        report(0, "OTA activate failed!");
        return false;
    }

    report(99, "Rebooting C6 (3s)...");
    vTaskDelay(pdMS_TO_TICKS(3000));

    report(100, "C6 FW Update Done!");
    return true;
}
static void c6_flash_worker_task(void *pv)
{
    c6_flash_task_ctx_t *ctx = (c6_flash_task_ctx_t *)pv;
    ctx->result = c6_flash_impl(ctx->entry_name, ctx->cb);
    ctx->done = true;
    vTaskDelete(NULL);
}
bool c6_flash_from_embedded_zip(const char *zip_entry_name, void (*progress_cb)(int percent, const char *status_text))
{
    c6_flash_task_ctx_t ctx = {zip_entry_name, progress_cb, false, false};
    if (xTaskCreate(c6_flash_worker_task, "c6_ota", 24576, &ctx, 5, NULL) != pdPASS)
        return false;
    while (!ctx.done)
        vTaskDelay(pdMS_TO_TICKS(50));
    return ctx.result;
}
