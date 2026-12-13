/* Captive-portal DNS for the device hotspot.
 *
 * While the protected AP is running, every A query is answered with the AP
 * address. Phones that join the hotspot therefore treat it as a captive
 * portal and open the management page automatically. The task is created once
 * and stays idle outside AP mode, so repeated AP start/stop cycles cannot race
 * on the UDP/53 socket.
 */
#include "reader.h"
#include <string.h>
#include <errno.h>
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "dns_portal";
static TaskHandle_t task;
static volatile bool active;
static int sockfd = -1;

static size_t skip_name(const uint8_t *buf, size_t len, size_t off)
{
    while (off < len) {
        uint8_t label = buf[off];
        if (label == 0) return off + 1;
        if ((label & 0xC0) == 0xC0) return off + 2 <= len ? off + 2 : len;
        if (label & 0xC0) return len; /* Invalid label type. */
        off += 1u + label;
    }
    return len;
}

static void dns_task(void *arg)
{
    (void)arg;
    uint8_t query[512], reply[512];
    static const uint8_t portal_ip[4] = {192, 168, 4, 1};

    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int length = recvfrom(sockfd, query, sizeof(query), 0,
                              (struct sockaddr *)&from, &from_len);
        if (length < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (!active || length < 12) continue;
        if ((query[2] & 0x80) != 0 || (query[3] & 0x0F) != 0) continue; /* Not a query. */
        uint16_t questions = ((uint16_t)query[4] << 8) | query[5];
        if (questions < 1) continue;

        size_t question_end = skip_name(query, (size_t)length, 12);
        if (question_end + 4 > (size_t)length) continue;
        uint16_t qtype = ((uint16_t)query[question_end] << 8) | query[question_end + 1];
        uint16_t qclass = ((uint16_t)query[question_end + 2] << 8) | query[question_end + 3];
        question_end += 4;

        memcpy(reply, query, question_end);
        reply[2] = (uint8_t)(0x84 | (query[2] & 0x01)); /* QR, AA, copied RD. */
        reply[3] = 0x00;                                /* No error. */
        reply[6] = 0x00;
        reply[7] = 0x00;
        reply[8] = reply[9] = reply[10] = reply[11] = 0; /* No extra records. */

        size_t reply_length = question_end;
        if (qtype == 1 && qclass == 1 && reply_length + 16 <= sizeof(reply)) {
            uint8_t *answer = reply + reply_length;
            answer[0] = 0xC0; answer[1] = 0x0C; /* Pointer to the question name. */
            answer[2] = 0x00; answer[3] = 0x01; /* TYPE A. */
            answer[4] = 0x00; answer[5] = 0x01; /* CLASS IN. */
            answer[6] = 0x00; answer[7] = 0x00;
            answer[8] = 0x00; answer[9] = 0x3C; /* TTL 60 s. */
            answer[10] = 0x00; answer[11] = 0x04;
            memcpy(answer + 12, portal_ip, 4);
            reply_length += 16;
            reply[7] = 0x01; /* ANCOUNT. */
        }
        (void)sendto(sockfd, reply, reply_length, 0,
                     (struct sockaddr *)&from, from_len);
    }
}

esp_err_t dns_portal_start(void)
{
    if (active) return ESP_OK;
    if (sockfd < 0) {
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) {
            ESP_LOGW(TAG, "socket: %d", errno);
            return ESP_FAIL;
        }
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        struct sockaddr_in address = {0};
        address.sin_family = AF_INET;
        address.sin_port = htons(53);
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&address, sizeof(address)) != 0) {
            ESP_LOGW(TAG, "bind UDP/53: %d", errno);
            close(fd);
            return ESP_FAIL;
        }
        sockfd = fd;
    }
    if (!task) {
        if (xTaskCreate(dns_task, "dns_portal", 4096, NULL, 4, &task) != pdPASS) {
            close(sockfd);
            sockfd = -1;
            return ESP_ERR_NO_MEM;
        }
    }
    active = true;
    ESP_LOGI(TAG, "Captive DNS enabled");
    return ESP_OK;
}

void dns_portal_stop(void)
{
    active = false;
}
