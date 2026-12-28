#pragma once
#include "fake_idf.h"
esp_err_t esp_task_wdt_status(TaskHandle_t t);
esp_err_t esp_task_wdt_delete(TaskHandle_t t);
