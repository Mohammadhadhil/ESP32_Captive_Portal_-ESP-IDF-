# ESP32 Captive Portal (ESP-IDF)
This project turns an ESP32 (specifically configured for the ESP32-S3, but works on others) into a Captive Portal.

If you have ever connected to public Wi-Fi at a hotel, airport, or coffee shop and had a login screen automatically pop up on your phone before you could use the internet, you have used a captive portal. This code replicates that exact behavior on an ESP32 microcontroller using the ESP-IDF framework.

## 🌟 Features
* Automatic Pop-Up: Automatically triggers the "Sign In to Network" screen on iOS, Android, and Windows devices.

* Lightweight DNS Server: Intercepts network requests to silently force devices to the configuration page.

* Wildcard HTTP Server: Catches all internet traffic and redirects it to the ESP32's internal web page.

* Embedded HTML: Serves a clean, mobile-friendly configuration page directly from the C code.

* Memory Efficient: Uses LRU (Least Recently Used) purging to prevent socket exhaustion and crashes.

## 🧠 How it Works (For Beginners)
When a smartphone connects to a Wi-Fi network, it secretly tries to ping a specific webpage (like captive.apple.com for iPhones or connectivitycheck.gstatic.com for Android).

If the phone can reach that page, it assumes it has internet. If the internet traffic is intercepted and redirected, the phone realizes it is behind a "Captive Portal" and shows a pop-up screen. Here is how this code tricks the phone:

1. The Access Point (SoftAP): The ESP32 broadcasts a Wi-Fi network named ESP32S3_Config.

2. The DNS Trick: When your phone connects, it asks the network, "What is the IP address for google.com?" The ESP32 has a built-in custom DNS server that answers, "I am google.com, my IP is 192.168.4.1" for every single website.

3. The Redirect: The phone tries to load its standard internet-check page. The ESP32's web server catches this request and replies, "Move along, the page you actually want is at http://192.168.4.1/."

4. The Webpage: The phone follows the redirect to 192.168.4.1/, and the ESP32 serves the custom HTML page embedded in the code.

## 🛠️ Hardware & Software Requirements
1. Hardware: ESP32, ESP32-S2, ESP32-S3, or ESP32-C3 development board.

2. Software: Espressif IoT Development Framework (ESP-IDF) v4.4 or v5.x.

## 🚀 How to Use
1. Clone this repository to your computer.

2. Open the project folder in your ESP-IDF environment (like the VS Code extension or command line).

3. Build the project, flash it to your ESP32, and open the monitor:

```cpp
Bash
idf.py build flash monitor
```
4. Take out your smartphone and go to your Wi-Fi settings.


5. Connect to the network `ESP32S3_Config` (Password: `12345678`).

6. Wait a few seconds, and the configuration portal will pop up automatically!

## 🔍 Code Deep Dive
If you want to modify this code, here are the main functions and what they do:

* `INDEX_HTML`: This is where the actual visual webpage lives. It is standard HTML and CSS squished into a C-string.

* `wifi_init_softap()`: Sets up the ESP32 as a Wi-Fi router. You can change the network name (`WIFI_AP_SSID`) and password (`WIFI_AP_PASS`) at the top of the file.

* `process_dns_queries()`: A very tiny, non-blocking DNS server. It listens on Port 53 and responds to all requests with the ESP32's IP address (`192.168.4.1`).

* `start_webserver()`: Starts the web server using esp_http_server. It uses a "wildcard" `(/*)` to catch all traffic.

* `captive_portal_handler()`: The traffic cop. It looks at what the phone is asking for. If the phone asks for the root page (/), it serves the HTML. If the phone sends a background internet probe (like Apple's `hotspot-detect.html`), it sends a specific response to force the pop-up.

## 🔧 Customization
To make this your own, you can easily change the following variables at the top of the C file:

```cpp
`#define WIFI_AP_SSID`      `"Your_Custom_Name"`
`#define WIFI_AP_PASS`      `"YourPassword"` // Leave empty "" for open network
```

To change how the webpage looks, edit the `INDEX_HTML` string. Remember to keep it lightweight, as it takes up memory on the microcontroller.

## NOTE : `ESP-IDF VERSION 5.4.1`