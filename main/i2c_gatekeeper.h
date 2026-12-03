#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_err.h"
#include "gt911_touch.h"
#include "rx8025t.h"

//---
extern gt911_touch touch;
extern QueueHandle_t g_i2c_queue;
//---
typedef enum
{
    I2C_CMD_TOUCH_READ,
    I2C_CMD_RTC_GET,
    I2C_CMD_RTC_SET
} gk_i2c_cmd_t;

typedef struct
{
    gk_i2c_cmd_t cmd;
    TaskHandle_t caller;
    union
    {
        struct
        {
            uint16_t *x;
            uint16_t *y;
            bool *touched;
        } touch;
        struct
        {
            rx8025t_time_t *t_out;
            const rx8025t_time_t *t_in;
            esp_err_t *err;
        } rtc;
    };
} gk_i2c_req_t;

static inline void vTaskI2CGatekeeper(void *pvParameters)
{
    gk_i2c_req_t req;
    while (1)
    {
        if (xQueueReceive(g_i2c_queue, &req, portMAX_DELAY) == pdTRUE)
        {
            switch (req.cmd)
            {
            case I2C_CMD_TOUCH_READ:
                *(req.touch.touched) = touch.getTouch(req.touch.x, req.touch.y);
                break;

            case I2C_CMD_RTC_GET:
                *(req.rtc.err) = rx8025t_get_time(req.rtc.t_out);
                break;

            case I2C_CMD_RTC_SET:
                *(req.rtc.err) = rx8025t_set_time(req.rtc.t_in);
                break;
            }
            if (req.caller != NULL)
            {
                xTaskNotifyGive(req.caller);
            }
        }
    }
}

static inline void i2c_gatekeeper_init(void)
{
    if (g_i2c_queue == NULL)
    {
        g_i2c_queue = xQueueCreate(8, sizeof(gk_i2c_req_t));
        xTaskCreatePinnedToCore(vTaskI2CGatekeeper, "I2C_Gatekeeper", 3072, NULL, 6, NULL, 0);
    }
}

static inline bool gk_get_touch(uint16_t *x, uint16_t *y)
{
    if (g_i2c_queue == NULL)
        return touch.getTouch(x, y);

    bool touched = false;
    gk_i2c_req_t req = {};
    req.cmd = I2C_CMD_TOUCH_READ;
    req.caller = xTaskGetCurrentTaskHandle();
    req.touch.x = x;
    req.touch.y = y;
    req.touch.touched = &touched;

    xTaskNotifyStateClear(NULL);
    if (xQueueSend(g_i2c_queue, &req, pdMS_TO_TICKS(500)) == pdTRUE)
    {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2500));
    }
    return touched;
}

static inline esp_err_t gk_rtc_get_time(rx8025t_time_t *t)
{
    if (g_i2c_queue == NULL)
        return rx8025t_get_time(t);

    esp_err_t err = ESP_ERR_TIMEOUT;
    gk_i2c_req_t req = {};
    req.cmd = I2C_CMD_RTC_GET;
    req.caller = xTaskGetCurrentTaskHandle();
    req.rtc.t_out = t;
    req.rtc.err = &err;

    xTaskNotifyStateClear(NULL);
    if (xQueueSend(g_i2c_queue, &req, pdMS_TO_TICKS(500)) == pdTRUE)
    {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1500));
    }
    return err;
}

static inline esp_err_t gk_rtc_set_time(const rx8025t_time_t *t)
{
    if (g_i2c_queue == NULL)
        return rx8025t_set_time(t);

    esp_err_t err = ESP_ERR_TIMEOUT;
    gk_i2c_req_t req = {};
    req.cmd = I2C_CMD_RTC_SET;
    req.caller = xTaskGetCurrentTaskHandle();
    req.rtc.t_in = t;
    req.rtc.err = &err;

    xTaskNotifyStateClear(NULL);
    if (xQueueSend(g_i2c_queue, &req, pdMS_TO_TICKS(500)) == pdTRUE)
    {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1500));
    }
    return err;
}
