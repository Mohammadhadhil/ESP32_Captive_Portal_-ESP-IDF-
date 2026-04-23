#include <string.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "nvs_flash.h"

#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_mac.h"

#define TASK1_DELAY 100

static const char *TAG = "CAPTIVE_PORTAL";

#define WIFI_AP_SSID      "ESP32S3_Config"
#define WIFI_AP_PASS      "12345678"
#define WIFI_AP_CHANNEL   1
#define WIFI_MAX_STA_CONN 4

static httpd_handle_t server = NULL;
static int dns_socket = -1;
static struct sockaddr_in dns_server_addr;

static void wifi_init_softap(void);
static void process_dns_queries(void);
static httpd_handle_t start_webserver(void);

/* ------------------------- HTML PAGE ------------------------- */

static const char *INDEX_HTML =
"<!DOCTYPE html>"
"<html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>ESP32 Config</title>"
"<style>"
"body{font-family:Arial,sans-serif;background:#f5f5f5;margin:0;padding:30px;text-align:center;}"
".card{max-width:420px;margin:auto;background:#fff;padding:24px;border-radius:12px;box-shadow:0 4px 20px rgba(0,0,0,.1);}"
"h1{margin-top:0;color:#333;}"
"p{color:#555;line-height:1.5;}"
"a.btn{display:inline-block;background:#007aff;color:#fff;text-decoration:none;padding:12px 18px;border-radius:8px;margin-top:10px;}"
"</style></head>"
"<body><div class='card'>"
"<h1>ESP32-S3 Config Portal</h1>"
"<p>Your phone is connected to the ESP32-S3 access point.</p>"
"<p>Open the configuration page here:</p>"
"<p><b>http://192.168.4.1/</b></p>"
"<a class='btn' href='/'>Open Portal</a>"
"</div></body></html>";

/* ------------------------- DNS SERVER ------------------------- */
/* Very small wildcard DNS responder for captive portal use */
static void process_dns_queries(void)
{
    if (dns_socket < 0) return;
    
    uint8_t rx_buffer[256];
    struct sockaddr_in source_addr;
    socklen_t socklen = sizeof(source_addr);
    
    // Set socket to non-blocking
    int flags = fcntl(dns_socket, F_GETFL, 0);
    fcntl(dns_socket, F_SETFL, flags | O_NONBLOCK);
    
    int len = recvfrom(dns_socket, rx_buffer, sizeof(rx_buffer), 0,
                       (struct sockaddr *)&source_addr, &socklen);
    
    if (len < 12) return;
    
    ESP_LOGD("DNS", "DNS query received, responding with 192.168.4.1");
    
    uint8_t tx_buffer[256];
    memcpy(tx_buffer, rx_buffer, len);
    
    // Set response flags
    tx_buffer[2] = 0x81;  // Response, No error
    tx_buffer[3] = 0x80;  // Authoritative answer
    
    // Set number of answer records to 1
    tx_buffer[6] = 0x00;
    tx_buffer[7] = 0x01;
    tx_buffer[8] = 0x00;
    tx_buffer[9] = 0x00;
    tx_buffer[10] = 0x00;
    tx_buffer[11] = 0x00;
    
    // Find the end of the query name
    int qname_end = 12;
    while (qname_end < len && rx_buffer[qname_end] != 0) {
        qname_end++;
    }
    qname_end += 5;  // Skip QTYPE and QCLASS
    
    // Build answer
    int resp_len = len;
    tx_buffer[resp_len++] = 0xC0;  // Pointer to name
    tx_buffer[resp_len++] = 0x0C;  // Offset 12
    tx_buffer[resp_len++] = 0x00;  // Type A
    tx_buffer[resp_len++] = 0x01;
    tx_buffer[resp_len++] = 0x00;  // Class IN
    tx_buffer[resp_len++] = 0x01;
    tx_buffer[resp_len++] = 0x00;  // TTL (60 sec)
    tx_buffer[resp_len++] = 0x00;
    tx_buffer[resp_len++] = 0x00;
    tx_buffer[resp_len++] = 0x3C;
    tx_buffer[resp_len++] = 0x00;  // Data length (4)
    tx_buffer[resp_len++] = 0x04;
    tx_buffer[resp_len++] = 192;   // 192.168.4.1
    tx_buffer[resp_len++] = 168;
    tx_buffer[resp_len++] = 4;
    tx_buffer[resp_len++] = 1;
    
    sendto(dns_socket, tx_buffer, resp_len, 0, 
           (struct sockaddr *)&source_addr, sizeof(source_addr));
}

// Initialize DNS server (call once)
void init_dns_server(void)
{
    dns_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (dns_socket < 0) {
        ESP_LOGE(TAG, "Failed to create DNS socket");
        return;
    }
    
    dns_server_addr.sin_family = AF_INET;
    dns_server_addr.sin_port = htons(53);
    dns_server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    
    if (bind(dns_socket, (struct sockaddr *)&dns_server_addr, sizeof(dns_server_addr)) < 0) {
        ESP_LOGE(TAG, "Failed to bind DNS socket");
        close(dns_socket);
        dns_socket = -1;
        return;
    }
    
    ESP_LOGI(TAG, "DNS responder initialized on port 53");
}

esp_err_t captive_portal_handler(httpd_req_t *req)
{
    const char *uri = req->uri;
    ESP_LOGI(TAG, "Captive portal request: %s", uri);

    // 1. THE FIX: If the client requests the root page, serve the actual HTML!
    if (strcmp(uri, "/") == 0) {
        httpd_resp_set_type(req, "text/html");
        httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    // 2. For Apple devices - they expect a 200 OK
    if (strstr(uri, "hotspot-detect.html") || strstr(uri, "library/test/success.html")) {
        httpd_resp_set_type(req, "text/html");
        const char *response = "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";
        httpd_resp_send(req, response, strlen(response));
        return ESP_OK;
    }

    // 3. For Windows NCSI
    if (strstr(uri, "connecttest.txt") || strstr(uri, "ncsi.txt")) {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_send(req, "Microsoft NCSI", strlen("Microsoft NCSI"));
        return ESP_OK;
    }

    // 4. For Android and everything else (Captive Portal Probes) - redirect to login
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t not_found_redirect_handler(httpd_req_t *req, httpd_err_code_t err)
{
    ESP_LOGW(TAG, "404 for URI %s, redirecting to portal", req->uri);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static httpd_handle_t start_webserver(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 16;                   // increase max URI handlers if needed
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_open_sockets = 5;                    // increase max sockets for concurrent connections

    // config.recv_wait_timeout = 10;  // Increase timeout
    // config.send_wait_timeout = 10;   // Increase timeout

    // // CRITICAL: Increase buffer sizes to handle long headers
    // config.stack_size = 8192;        // Increase stack size for each session
    // config.lru_purge_enable = true;  // Enable LRU purge to free old sessions
    
    // // Increase task pool size for better concurrency
    // config.task_priority = tskIDLE_PRIORITY + 5;
    // config.close_fn = NULL;    

    if (httpd_start(&server, &config) == ESP_OK) {
    //     httpd_uri_t root = {
    //         .uri      = "/",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &root);

    //     httpd_uri_t gen204 = {
    //         .uri      = "/generate_204",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &gen204);

    //     httpd_uri_t gen204_alt = {
    //         .uri      = "/gen_204",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &gen204_alt);

    //     httpd_uri_t hotspot = {
    //         .uri      = "/hotspot-detect.html",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &hotspot);

    //     httpd_uri_t library = {
    //         .uri      = "/library/test/success.html",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &library);

    //     httpd_uri_t connecttest = {
    //         .uri      = "/connecttest.txt",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &connecttest);

    //     httpd_uri_t ncsi = {
    //         .uri      = "/ncsi.txt",
    //         .method   = HTTP_GET,
    //         .handler  = captive_portal_handler,
    //         .user_ctx = NULL
    //     };
    //     httpd_register_uri_handler(server, &ncsi);

        httpd_uri_t catchall = {
            .uri      = "/*",
            .method   = HTTP_GET,
            .handler  = captive_portal_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(server, &catchall);

        httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, not_found_redirect_handler);

        init_dns_server();

        ESP_LOGI(TAG, "HTTP server started");
        return server;
    }

    ESP_LOGE(TAG, "Failed to start HTTP server");
    return NULL;
}

/* ------------------------- WIFI EVENTS ------------------------- */

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_AP_START:
                ESP_LOGI(TAG, "WiFi AP started");
                break;
            case WIFI_EVENT_AP_STACONNECTED: {
                wifi_event_ap_staconnected_t *event = (wifi_event_ap_staconnected_t *)event_data;
                ESP_LOGI(TAG, "Station connected: " MACSTR ", AID=%d",
                         MAC2STR(event->mac), event->aid);
                break;
            }
            case WIFI_EVENT_AP_STADISCONNECTED: {
                wifi_event_ap_stadisconnected_t *event = (wifi_event_ap_stadisconnected_t *)event_data;
                ESP_LOGI(TAG, "Station disconnected: " MACSTR ", AID=%d",
                         MAC2STR(event->mac), event->aid);
                break;
            }
            default:
                break;
        }
    }
}

static void wifi_init_softap(void)
{
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &wifi_event_handler,
                                                        NULL,
                                                        NULL));

    wifi_config_t wifi_config = {
        .ap = {
            .ssid = WIFI_AP_SSID,
            .ssid_len = strlen(WIFI_AP_SSID),
            .channel = WIFI_AP_CHANNEL,
            .password = WIFI_AP_PASS,
            .max_connection = WIFI_MAX_STA_CONN,
            .authmode = WIFI_AUTH_WPA_WPA2_PSK
        },
    };

    if (strlen(WIFI_AP_PASS) == 0) {
        wifi_config.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "AP started. SSID:%s password:%s", WIFI_AP_SSID, WIFI_AP_PASS);
    ESP_LOGI(TAG, "Open in browser: http://192.168.4.1");
}


void process_dns_queries_task(void *pvParameters)
{
  const TickType_t vPeriodicTaskPreiod = TASK1_DELAY;
  TickType_t xLastWakeTime;
  xLastWakeTime = xTaskGetTickCount();

  while (1)
  {
    vTaskDelayUntil(&xLastWakeTime, vPeriodicTaskPreiod);
    process_dns_queries();
  }
  vTaskDelete(NULL);
}

/* ------------------------- APP MAIN ------------------------- */

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_softap();
    start_webserver();

    xTaskCreate(process_dns_queries_task, "process_dns_queries_task", 4096, NULL, 5, NULL);

    //     while (1) {
    //     // Process DNS queries (non-blocking)
    //     process_dns_queries();
        
    //     // Your existing loop code
    //     vTaskDelay(pdMS_TO_TICKS(100));  // Adjust delay as needed
    // }
}