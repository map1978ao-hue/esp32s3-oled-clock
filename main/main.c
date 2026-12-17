#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c.h"
#include "driver/temperature_sensor.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "wifi_config.h"

#define OLED_ADDR 0x3C
#define I2C_PORT I2C_NUM_0
#define OLED_SDA 41
#define OLED_SCL 42
#define OLED_W 128
#define OLED_H 64

static const char *TAG = "OLED_CLOCK";
static uint8_t fb[OLED_W * OLED_H / 8];
static bool wifi_connected = false;
static int wifi_rssi = 0;
static temperature_sensor_handle_t temp_handle = NULL;

static esp_err_t oled_cmd(uint8_t cmd) {
    uint8_t b[2] = {0x00, cmd};
    return i2c_master_write_to_device(I2C_PORT, OLED_ADDR, b, sizeof(b), pdMS_TO_TICKS(100));
}
static esp_err_t oled_data(const uint8_t *data, size_t len) {
    uint8_t packet[129];
    while (len) {
        size_t n = len > 128 ? 128 : len;
        packet[0] = 0x40;
        memcpy(packet + 1, data, n);
        esp_err_t e = i2c_master_write_to_device(I2C_PORT, OLED_ADDR, packet, n + 1, pdMS_TO_TICKS(200));
        if (e != ESP_OK) return e;
        data += n; len -= n;
    }
    return ESP_OK;
}
static void oled_init(void) {
    i2c_config_t c = {.mode=I2C_MODE_MASTER, .sda_io_num=OLED_SDA, .scl_io_num=OLED_SCL,
        .sda_pullup_en=GPIO_PULLUP_ENABLE, .scl_pullup_en=GPIO_PULLUP_ENABLE,
        .master.clk_speed=100000};
    ESP_ERROR_CHECK(i2c_param_config(I2C_PORT, &c));
    ESP_ERROR_CHECK(i2c_driver_install(I2C_PORT, c.mode, 0, 0, 0));
    vTaskDelay(pdMS_TO_TICKS(100));
    const uint8_t init[] = {0xAE,0xD5,0x80,0xA8,0x3F,0xD3,0x00,0x40,0x8D,0x14,0x20,0x00,0xA1,0xC8,0xDA,0x12,0x81,0x7F,0xD9,0xF1,0xDB,0x40,0xA4,0xA6,0xAF};
    for (size_t i=0;i<sizeof(init);i++) oled_cmd(init[i]);
}
static void oled_flush(void) {
    for (int page=0; page<8; page++) {
        oled_cmd(0xB0 + page); oled_cmd(0x00); oled_cmd(0x10);
        oled_data(&fb[page*128],128);
    }
}
static void px(int x,int y,bool on) {
    if(x<0||x>=128||y<0||y>=64) return;
    uint8_t m=1<<(y&7); uint8_t *p=&fb[(y>>3)*128+x];
    if(on) *p|=m; else *p&=~m;
}
static const uint8_t digits[10][5] = {
 {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
 {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
 {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
 {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
 {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E}
};
static void draw_char(char ch,int x,int y,int scale) {
    if(ch>='0'&&ch<='9') {
        const uint8_t *g=digits[ch-'0'];
        for(int col=0;col<5;col++) for(int row=0;row<7;row++)
            if(g[col]&(1<<row)) for(int dx=0;dx<scale;dx++) for(int dy=0;dy<scale;dy++) px(x+col*scale+dx,y+row*scale+dy,true);
    } else if(ch==':') {
        for(int k=0;k<2;k++) for(int dx=0;dx<scale;dx++) for(int dy=0;dy<scale;dy++) px(x+dx,y+(k?5:1)*scale+dy,true);
    } else if(ch=='C') {
        const uint8_t g[5] = {0x3E,0x41,0x41,0x41,0x22};
        for(int col=0;col<5;col++) for(int row=0;row<7;row++)
            if(g[col]&(1<<row)) for(int dx=0;dx<scale;dx++) for(int dy=0;dy<scale;dy++) px(x+col*scale+dx,y+row*scale+dy,true);
    } else if(ch=='-' || ch=='.' || ch=='/') {
        if(ch=='-') for(int i=0;i<4*scale;i++) px(x+i,y+3*scale,true);
        if(ch=='.') px(x,y+6*scale,true);
        if(ch=='/') for(int i=0;i<7*scale;i++) px(x+(6-i)*scale,y+i*scale,true);
    }
}
static void draw_text(const char *s,int x,int y,int scale) {
    while(*s) { draw_char(*s,x,y,scale); x += ( *s==':' ? 3 : 6)*scale; s++; }
}
static void draw_wifi(int x,int y) {
    if(!wifi_connected) { for(int i=0;i<9;i++) px(x+i,y+8,true); return; }
    int bars = wifi_rssi > -55 ? 4 : wifi_rssi > -67 ? 3 : wifi_rssi > -78 ? 2 : 1;
    for(int b=0;b<4;b++) for(int yy=0;yy<(b+1)*2;yy++) if(b<bars) px(x+b*3,y+8-yy,true);
}
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_START) esp_wifi_connect();
    else if(base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED) { wifi_connected=false; esp_wifi_connect(); }
    else if(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP) wifi_connected=true;
}
static void wifi_start(void) {
    if(strlen(WIFI_SSID)==0) { ESP_LOGW(TAG,"Wi-Fi credentials not configured"); return; }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,&wifi_event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,&wifi_event,NULL));
    wifi_config_t wc={0};
    strlcpy((char*)wc.sta.ssid,WIFI_SSID,sizeof(wc.sta.ssid));
    strlcpy((char*)wc.sta.password,WIFI_PASSWORD,sizeof(wc.sta.password));
    wc.sta.threshold.authmode=WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&wc));
    ESP_ERROR_CHECK(esp_wifi_start());
}
static void start_sntp(void) {
    setenv("TZ","EET-2EEST,M3.5.0/3,M10.5.0/4",1); tzset();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0,"pool.ntp.org");
    esp_sntp_init();
}
void app_main(void) {
    esp_err_t nvs=nvs_flash_init();
    if(nvs==ESP_ERR_NVS_NO_FREE_PAGES||nvs==ESP_ERR_NVS_NEW_VERSION_FOUND) { ESP_ERROR_CHECK(nvs_flash_erase()); nvs=nvs_flash_init(); }
    ESP_ERROR_CHECK(nvs);
    oled_init();
    wifi_start();
    start_sntp();
    temperature_sensor_config_t tcfg=TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if(temperature_sensor_install(&tcfg,&temp_handle)==ESP_OK) temperature_sensor_enable(temp_handle);
    TickType_t last_switch = xTaskGetTickCount();
    bool info_screen = false;
    while(1) {
        TickType_t ticks = xTaskGetTickCount();
        if ((ticks - last_switch) >= pdMS_TO_TICKS(20000)) {
            info_screen = !info_screen;
            last_switch = ticks;
        }

        memset(fb,0,sizeof(fb));
        time_t now=time(NULL); struct tm ti={0}; localtime_r(&now,&ti);
        char line[32];

        if (wifi_connected) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap)==ESP_OK) wifi_rssi=ap.rssi;
        }

        float temp=0;
        bool temp_ok = temp_handle && temperature_sensor_get_celsius(temp_handle,&temp)==ESP_OK;

        if (!info_screen) {
            // First 20 seconds: large clock only, centered.
            if(ti.tm_year>120) snprintf(line,sizeof(line),"%02d:%02d",ti.tm_hour,ti.tm_min);
            else snprintf(line,sizeof(line),"--:--");
            draw_text(line,12,18,4);
        } else {
            // Second screen: temperature and Wi-Fi signal on top, date below, clock centered at the bottom.
            if(wifi_connected) snprintf(line,sizeof(line),"%d",wifi_rssi);
            else snprintf(line,sizeof(line),"--");
            draw_wifi(4,0);
            draw_text(line,18,0,1);

            if(temp_ok) {
                snprintf(line,sizeof(line),"%d", (int)(temp+0.5f));
                draw_text(line,96,0,1);
                draw_char('C',114,0,1);
            } else {
                draw_text("--",96,0,1);
            }

            if(ti.tm_year>120) snprintf(line,sizeof(line),"%02d/%02d/%04d",ti.tm_mday,ti.tm_mon+1,ti.tm_year+1900);
            else snprintf(line,sizeof(line),"--/--/----");
            draw_text(line,34,13,1);

            if(ti.tm_year>120) snprintf(line,sizeof(line),"%02d:%02d",ti.tm_hour,ti.tm_min);
            else snprintf(line,sizeof(line),"--:--");
            draw_text(line,12,34,4);
        }

        oled_flush();
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}
