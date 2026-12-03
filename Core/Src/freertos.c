/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : freertos.c
  * Description        : Code for freertos applications
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN Variables */

/* USER CODE END Variables */

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN FunctionPrototypes */

/* USER CODE END FunctionPrototypes */

/* GetIdleTaskMemory prototype (linked to static allocation support) */
void vApplicationGetIdleTaskMemory( StaticTask_t **ppxIdleTaskTCBBuffer, StackType_t **ppxIdleTaskStackBuffer, uint32_t *pulIdleTaskStackSize );

/* USER CODE BEGIN GET_IDLE_TASK_MEMORY */
static StaticTask_t xIdleTaskTCBBuffer;
static StackType_t xIdleStack[configMINIMAL_STACK_SIZE];

void vApplicationGetIdleTaskMemory( StaticTask_t **ppxIdleTaskTCBBuffer, StackType_t **ppxIdleTaskStackBuffer, uint32_t *pulIdleTaskStackSize )
{
  *ppxIdleTaskTCBBuffer = &xIdleTaskTCBBuffer;
  *ppxIdleTaskStackBuffer = &xIdleStack[0];
  *pulIdleTaskStackSize = configMINIMAL_STACK_SIZE;
  /* place for user code */
}
/* USER CODE END GET_IDLE_TASK_MEMORY */

/* Private application code --------------------------------------------------*/
/* USER CODE BEGIN Application */


#include "app_tasks.h"
#include "app_config.h"
#include "adc_sensor.h"
#include "edm_selftest.h"
#include "flash_log.h"
#include "health.h"
#include "mpu6500.h"
#include "oled.h"
#include "protocol.h"
#include "capture.h"
#include "queue.h"
#include "semphr.h"
#include <string.h>
#include <math.h>

extern ADC_HandleTypeDef hadc1;
extern I2C_HandleTypeDef hi2c1;
extern SPI_HandleTypeDef hspi1;
extern UART_HandleTypeDef huart1;

typedef struct {
    uint16_t temperature, light, pot, threshold, sample_min_ms, sample_max_ms;
    uint32_t samples, sample_errors, overruns, dropped, saved, storage_errors;
    uint32_t write_denied, storage_unavailable, storage_io_errors;
    uint32_t storage_queue_drops, storage_verify_errors;
    uint32_t adc_errors, i2c_errors, i2c_recoveries, rx_overflows;
    uint32_t uart_errors, frame_errors, oled_errors, i2c_wait_ms, oled_hold_ms;
    uint8_t alarm, flash_ready, write_enabled, selftest;
    uint8_t valid_slots, invalid_slots, unknown_slots, last_storage_result;
    uint8_t jedec[3];
    uint8_t record_writing, record_result, record_error;
    uint32_t max_sample_gap_ms, sample_gaps, motion_metric;
} AppState;

static volatile AppState state;
static volatile uint32_t task_progress[HEALTH_TASK_COUNT];
static volatile uint8_t tasks_started;
static uint32_t reset_flags;
static volatile Sample latest_sample;
static volatile uint8_t latest_ready;
static volatile uint32_t edm_flash_log_write_request;
static volatile uint32_t edm_synthetic_event_request;
#if EDM_ENABLE_WATCHDOG
static volatile uint32_t edm_watchdog_test_request;
#endif
static SemaphoreHandle_t i2c_mutex;
static QueueHandle_t storage_requests, storage_replies;
static volatile TaskHandle_t sensor_handle, storage_handle, ui_handle;
static Capture capture;
static volatile uint8_t recording_capture;
static volatile uint8_t event_owned;
static Monitor monitor;
static FrameParser parser;
/* Producer: SensorTask. Consumer: UI. Critical sections only cover one record. */
static uint8_t stream_queue[STREAM_QUEUE_DEPTH][STREAM_PAYLOAD_BYTES];
static volatile uint8_t stream_enabled, stream_head, stream_count;
static uint32_t stream_drop_count, stream_last_request;
static volatile uint32_t record_policy_generation;
static uint16_t adc_generation;
static volatile uint8_t adc_valid;
static DMA_HandleTypeDef uart_rx_dma, uart_tx_dma;
static uint8_t uart_tx_buffer[PROTOCOL_MAX_FRAME];
static Message uart_reply;
static uint8_t uart_reply_waiting;
static volatile uint8_t uart_buffer[128];
static volatile uint32_t uart_rx_epoch, uart_rx_wraps;

static void mark_progress(unsigned task)
{
    task_progress[task] = HAL_GetTick();
    /* Each task sets its own bit once, before its normal loop. */
    if (!(tasks_started & (1U << task))) {
        taskENTER_CRITICAL();
        tasks_started |= (uint8_t)(1U << task);
        taskEXIT_CRITICAL();
    }
}

#if EDM_ENABLE_WATCHDOG
static void start_watchdog(void)
{
    uint32_t start;
    SET_BIT(DBGMCU->CR, DBGMCU_CR_DBG_IWDG_STOP);
    IWDG->KR = 0xCCCCU;
    IWDG->KR = 0x5555U;
    IWDG->PR = 6U; /* 256 divider, about 8 seconds at nominal 40 kHz LSI. */
    IWDG->RLR = 1250U;
    start = HAL_GetTick();
    while (IWDG->SR != 0U) {
        if (HAL_GetTick() - start >= 20U) Error_Handler();
    }
    IWDG->KR = 0xAAAAU;
}
#endif

void App_Init(void)
{
    i2c_mutex = xSemaphoreCreateMutex();
    storage_requests = xQueueCreate(2, sizeof(Message));
    storage_replies = xQueueCreate(1, sizeof(Message));
    if (!i2c_mutex || !storage_requests || !storage_replies) Error_Handler();
    reset_flags = RCC->CSR & 0xFE000000UL;
    __HAL_RCC_CLEAR_RESET_FLAGS();
#if EDM_ENABLE_WATCHDOG
    start_watchdog();
#endif
    state.selftest = 0xFF;
    state.threshold = Monitor_Threshold(2048);
}

static int capture_sample(const Sample *sample, int synthetic)
{
    Message notice = {0};
    int trigger = Monitor_Update(&monitor, sample, state.threshold);
    unsigned result = Capture_Push(&capture, sample, trigger, event_owned, synthetic);
    state.alarm = monitor.active;
    state.motion_metric = monitor.filtered;
    recording_capture = capture.active;
    if (result & CAPTURE_DROPPED) ++state.dropped;
    if (result & CAPTURE_READY) {
        event_owned = 1;
        if (xQueueSend(storage_requests, &notice, 0) != pdPASS) {
            event_owned = 0;
            ++state.dropped;
            ++state.storage_queue_drops;
            state.record_result = RECORD_DROPPED;
            state.record_error = 0;
        }
    }
    return trigger;
}

static void queue_stream_sample(int synthetic, int trigger)
{
    uint8_t *payload;
    unsigned axis;
    if (!stream_enabled) return;
    taskENTER_CRITICAL();
    if (stream_count == STREAM_QUEUE_DEPTH) {
        stream_head = (stream_head + 1U) % STREAM_QUEUE_DEPTH;
        --stream_count;
        ++stream_drop_count;
    }
    payload = stream_queue[(stream_head + stream_count) % STREAM_QUEUE_DEPTH];
    Wire_Put32(payload, state.samples);
    Wire_Put32(payload + 4, latest_sample.time_ms);
    for (axis = 0; axis < 6; ++axis)
        Wire_Put16(payload + 8 + 2U * axis, (uint16_t)latest_sample.axes[axis]);
    Wire_Put32(payload + 20, monitor.filtered);
    Wire_Put16(payload + 24, state.threshold);
    Wire_Put16(payload + 26, state.temperature);
    Wire_Put16(payload + 28, state.light);
    Wire_Put16(payload + 30, state.pot);
    Wire_Put16(payload + 32, adc_generation);
    payload[34] = adc_valid;
    payload[35] = (state.alarm ? STREAM_ALARM : 0U) |
                  (trigger ? STREAM_TRIGGER : 0U) |
                  (synthetic ? STREAM_SYNTHETIC : 0U);
    ++stream_count;
    taskEXIT_CRITICAL();
}

static void sample_gap(void)
{
    Monitor_Gap(&monitor);
    if (Capture_Gap(&capture)) ++state.dropped;
    recording_capture = 0;
}

/* SWD-only. Real I2C and timing stay active during synthetic tests. */
static int apply_synthetic_sample(Sample *sample)
{
    static uint16_t step;
    static uint8_t remaining;
    uint32_t request;
    unsigned i;
    if (step == PRE_SAMPLE_COUNT + POST_SAMPLE_COUNT + 50U) {
        step = 0;
        sample_gap();
        memset(&monitor, 0, sizeof(monitor));
    }
    if (step == 0) {
        if (event_owned || capture.active) return 0;
        if (remaining == 0) {
            request = edm_synthetic_event_request;
            if (request == SYNTHETIC_EVENT_MAGIC) {
                remaining = 1;
            } else if ((request & 0xFFFFFF00UL) == SYNTHETIC_BATCH_MAGIC &&
                       (request & 0xFFU) > 0 && (request & 0xFFU) <= EVENT_SLOT_COUNT + 1U) {
                remaining = (uint8_t)request;
            } else {
                return 0;
            }
            edm_synthetic_event_request = 0;
        }
        --remaining;
        Capture_Gap(&capture);
        memset(&monitor, 0, sizeof(monitor));
    }
    ++step;
    for (i = 0; i < 6; ++i) sample->axes[i] = 0;
    if (step > PRE_SAMPLE_COUNT + 5U && step <= PRE_SAMPLE_COUNT + 35U)
        sample->axes[0] = (step & 1U) ? 25000 : -25000;
    return 1;
}

static void read_adc_inputs(void)
{
    uint16_t value;
    adc_valid = 0;
    if (ADC_SensorRead(&hadc1, ADC_CHANNEL_0, &value) == HAL_OK) {
        state.temperature = value;
        adc_valid |= 1U;
    } else ++state.adc_errors;
    if (ADC_SensorRead(&hadc1, ADC_CHANNEL_1, &value) == HAL_OK) {
        state.light = value;
        adc_valid |= 2U;
    } else ++state.adc_errors;
    if (ADC_SensorRead(&hadc1, ADC_CHANNEL_2, &value) == HAL_OK) {
        state.pot = value;
        state.threshold = Monitor_Threshold(value);
        adc_valid |= 4U;
    } else ++state.adc_errors;
    ++adc_generation;
}

/* Called only while owning the I2C mutex. Release open-drain pins before
 * clearing the STM32F1 master state and generating a STOP. */
static void recover_i2c_if_busy(void)
{
    const uint16_t scl = GPIO_PIN_6, sda = GPIO_PIN_7;
    GPIO_InitTypeDef pins = {0};
    unsigned pulse;
    if (__HAL_I2C_GET_FLAG(&hi2c1, I2C_FLAG_BUSY) == RESET) return;
    if (HAL_I2C_DeInit(&hi2c1) != HAL_OK) return;
    ++state.i2c_recoveries;

    HAL_GPIO_WritePin(GPIOB, scl | sda, GPIO_PIN_SET);
    pins.Pin = scl | sda;
    pins.Mode = GPIO_MODE_OUTPUT_OD;
    pins.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB, &pins);
    for (pulse = 0; pulse < 9 && HAL_GPIO_ReadPin(GPIOB, scl) == GPIO_PIN_SET &&
         HAL_GPIO_ReadPin(GPIOB, sda) == GPIO_PIN_RESET; ++pulse) {
        HAL_GPIO_WritePin(GPIOB, scl, GPIO_PIN_RESET);
        for (volatile unsigned delay = 0; delay < 100U; ++delay) __NOP();
        HAL_GPIO_WritePin(GPIOB, scl, GPIO_PIN_SET);
        for (volatile unsigned delay = 0; delay < 100U; ++delay) __NOP();
    }
    if ((GPIOB->IDR & (scl | sda)) == (scl | sda)) {
        HAL_GPIO_WritePin(GPIOB, sda, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(GPIOB, scl, GPIO_PIN_RESET);
        for (volatile unsigned delay = 0; delay < 100U; ++delay) __NOP();
        HAL_GPIO_WritePin(GPIOB, scl, GPIO_PIN_SET);
        for (volatile unsigned delay = 0; delay < 100U; ++delay) __NOP();
        HAL_GPIO_WritePin(GPIOB, sda, GPIO_PIN_SET);
    }
    __HAL_RCC_I2C1_CLK_ENABLE();
    SET_BIT(hi2c1.Instance->CR1, I2C_CR1_SWRST);
    CLEAR_BIT(hi2c1.Instance->CR1, I2C_CR1_SWRST);
    (void)HAL_I2C_Init(&hi2c1);
}

void App_SensorTask(void)
{
    const TickType_t period = pdMS_TO_TICKS(SAMPLE_PERIOD_MS);
    Mpu6500 imu = {&hi2c1, 0};
    HAL_StatusTypeDef result = HAL_ERROR;
    TickType_t wake, start, elapsed;
    uint32_t previous_sample_ms = 0;
    Sample sample;
    unsigned adc_divider = 0, retry = 0, settling = 0;
    int imu_ready = 0, warming, continuous = 0, synthetic;
    int trigger;
    int adc_ready = ADC_SensorInit(&hadc1) == HAL_OK;

    if (!adc_ready) ++state.adc_errors;
    sensor_handle = xTaskGetCurrentTaskHandle();
    wake = xTaskGetTickCount();
    for (;;) {
        mark_progress(HEALTH_SENSOR);
#if EDM_ENABLE_WATCHDOG
        if (edm_watchdog_test_request == WATCHDOG_TEST_MAGIC &&
            edm_flash_log_write_request == 0U && !event_owned && !capture.active) {
            edm_watchdog_test_request = 0;
            vTaskDelay(pdMS_TO_TICKS(16000U));
        }
#endif
        if (xTaskGetTickCount() - wake >= period) {
            ++state.overruns;
            sample_gap();
            continuous = 0;
            wake = xTaskGetTickCount();
        }
        if (!imu_ready && retry == 0) {
            if (xSemaphoreTake(i2c_mutex, pdMS_TO_TICKS(5)) == pdPASS) {
                recover_i2c_if_busy();
                imu_ready = MPU6500_Init(&imu) == HAL_OK;
                if (!imu_ready) ++state.i2c_errors;
                if (imu_ready) settling = (IMU_SETTLE_MS + SAMPLE_PERIOD_MS - 1U) / SAMPLE_PERIOD_MS;
                xSemaphoreGive(i2c_mutex);
            }
            retry = 50;
        }
        if (retry) --retry;
        result = HAL_ERROR;
        start = xTaskGetTickCount();
        warming = settling != 0U;
        if (warming) {
            --settling;
        } else if (imu_ready && xSemaphoreTake(i2c_mutex, pdMS_TO_TICKS(5)) == pdPASS) {
            elapsed = xTaskGetTickCount() - start;
            if (elapsed > state.i2c_wait_ms) state.i2c_wait_ms = elapsed;
            /* Clear a stranded bus before HAL's internal 25 ms BUSY wait. */
            recover_i2c_if_busy();
            sample.time_ms = HAL_GetTick();
            result = __HAL_I2C_GET_FLAG(&hi2c1, I2C_FLAG_BUSY) == RESET ?
                     MPU6500_Read(&imu, sample.axes) : HAL_BUSY;
            if (result != HAL_OK) {
                ++state.i2c_errors;
                recover_i2c_if_busy();
                if (xTaskGetTickCount() - start < pdMS_TO_TICKS(SAMPLE_PERIOD_MS / 2U) &&
                    __HAL_I2C_GET_FLAG(&hi2c1, I2C_FLAG_BUSY) == RESET) {
                    sample.time_ms = HAL_GetTick();
                    result = MPU6500_Read(&imu, sample.axes);
                }
                if (result != HAL_OK) {
                    imu_ready = 0;
                    retry = 0;
                }
            }
            xSemaphoreGive(i2c_mutex);
        } else if (imu_ready && xTaskGetTickCount() - start > state.i2c_wait_ms) {
            state.i2c_wait_ms = xTaskGetTickCount() - start;
        }
        if (result == HAL_OK) {
            if (continuous) {
                uint32_t interval = sample.time_ms - previous_sample_ms;
                if (interval > UINT16_MAX) interval = UINT16_MAX;
                if (state.sample_min_ms == 0U || interval < state.sample_min_ms)
                    state.sample_min_ms = (uint16_t)interval;
                if (interval > state.sample_max_ms) state.sample_max_ms = (uint16_t)interval;
            }
            if (state.samples != 0U) {
                uint32_t gap = sample.time_ms - previous_sample_ms;
                if (gap > state.max_sample_gap_ms) state.max_sample_gap_ms = gap;
                if (gap > SAMPLE_PERIOD_MS + SAMPLE_PERIOD_MS / 2U) ++state.sample_gaps;
            }
            previous_sample_ms = sample.time_ms;
            continuous = 1;
            ++state.samples;
            taskENTER_CRITICAL();
            latest_sample = sample;
            latest_ready = 1;
            taskEXIT_CRITICAL();
            synthetic = apply_synthetic_sample(&sample);
            trigger = capture_sample(&sample, synthetic);
            queue_stream_sample(synthetic, trigger);
        } else if (!warming) {
            ++state.sample_errors;
            continuous = 0;
            sample_gap();
        }
        if (++adc_divider >= 10U) {
            adc_divider = 0;
            if (adc_ready) read_adc_inputs();
        }
        elapsed = xTaskGetTickCount() - wake;
        if (elapsed >= period) {
            ++state.overruns;
            sample_gap();
            continuous = 0;
            wake = xTaskGetTickCount();
        }
        vTaskDelayUntil(&wake, period);
    }
}

static void flash_poll_delay(void)
{
    vTaskDelay(1);
}

static void update_slot_counts(const FlashLog *log)
{
    unsigned i;
    uint8_t valid = 0, invalid = 0, unknown = 0;
    if (log->ready) {
        for (i = 0; i < EVENT_SLOT_COUNT; ++i) {
            valid += log->slots[i].state == SLOT_VALID;
            invalid += log->slots[i].state == SLOT_INVALID;
            unknown += log->slots[i].state == SLOT_UNKNOWN;
        }
    }
    taskENTER_CRITICAL();
    state.valid_slots = valid;
    state.invalid_slots = invalid;
    state.unknown_slots = unknown;
    taskEXIT_CRITICAL();
}

static void send_sample(Message *reply, const Sample *sample)
{
    unsigned i;
    Wire_Put32(reply->payload + 1, sample->time_ms);
    for (i = 0; i < 6; ++i) Wire_Put16(reply->payload + 5 + 2U * i, (uint16_t)sample->axes[i]);
    reply->length = 17;
}

static void record_storage_error(W25Q_Result result)
{
    ++state.storage_errors;
    state.last_storage_result = (uint8_t)result;
    if (result == W25Q_SPI_ERROR || result == W25Q_TIMEOUT)
        ++state.storage_io_errors;
    if (result == W25Q_VERIFY_FAILED) ++state.storage_verify_errors;
}

static void storage_reply(FlashLog *log, const Message *request)
{
    Message reply = {0};
    Sample sample;
    const LogSlot *slot;
    W25Q_Result result;
    reply.command = request->command | 0x80U;
    reply.id = request->id;
    reply.length = 1;
    if (!log->ready) {
        reply.payload[0] = REPLY_IO;
    } else if (request->command == CMD_RECORD) {
        /* Confirm the whole partition again, including apparently empty sectors. */
        result = FlashLog_Scan(log);
        update_slot_counts(log);
        state.flash_ready = log->ready;
        if (result != W25Q_OK) {
            record_storage_error(result);
            reply.payload[0] = REPLY_IO;
        } else if (state.unknown_slots != 0 || state.invalid_slots != 0) {
            reply.payload[0] = REPLY_UNSAFE;
        } else {
            taskENTER_CRITICAL();
            if (Wire_Get32(request->payload + 1) == record_policy_generation) {
                edm_flash_log_write_request = FLASH_WRITE_MAGIC;
                state.write_enabled = 1;
            } else {
                reply.payload[0] = REPLY_BUSY;
            }
            taskEXIT_CRITICAL();
        }
    } else if (request->command == CMD_LIST) {
        slot = &log->slots[request->payload[0]];
        if (slot->state == SLOT_VALID) {
            Wire_Put32(reply.payload + 1, slot->sequence);
            Wire_Put32(reply.payload + 5, slot->trigger_ms);
            reply.payload[9] = slot->synthetic;
            reply.length = 10;
        } else {
            reply.payload[0] = REPLY_MISSING;
        }
    } else if (request->command == CMD_VERIFY) {
        result = FlashLog_Verify(log, Wire_Get32(request->payload));
        if (result == W25Q_RANGE) {
            reply.payload[0] = REPLY_MISSING;
        } else if (result != W25Q_OK) {
            reply.payload[0] = result == W25Q_VERIFY_FAILED ? REPLY_CORRUPT : REPLY_IO;
            record_storage_error(result);
            update_slot_counts(log);
        } else {
            Wire_Put16(reply.payload + 1, EVENT_SAMPLE_COUNT);
            Wire_Put16(reply.payload + 3, PRE_SAMPLE_COUNT);
            reply.length = 5;
        }
    } else {
        result = FlashLog_Read(log, Wire_Get32(request->payload),
                               Wire_Get16(request->payload + 4), &sample);
        if (result == W25Q_OK) {
            send_sample(&reply, &sample);
        } else if (result == W25Q_RANGE) {
            reply.payload[0] = REPLY_MISSING;
        } else {
            reply.payload[0] = REPLY_IO;
            record_storage_error(result);
        }
    }
    (void)xQueueSend(storage_replies, &reply, 0);
}

void App_StorageTask(void)
{
    static W25Q flash = {&hspi1, FLASH_CS_GPIO_Port, FLASH_CS_Pin, {0}, 0, flash_poll_delay};
    static FlashLog log;
    Message request;
    W25Q_Result result;
    storage_handle = xTaskGetCurrentTaskHandle();
    log.flash = &flash;
    mark_progress(HEALTH_STORAGE);
    result = W25Q_Probe(&flash);
    taskENTER_CRITICAL();
    memcpy((void *)state.jedec, flash.jedec, sizeof(flash.jedec));
    taskEXIT_CRITICAL();
    if (result == W25Q_OK) result = FlashLog_Scan(&log);
    if (result != W25Q_OK) record_storage_error(result);
    update_slot_counts(&log);
    state.flash_ready = log.ready;
    for (;;) {
        mark_progress(HEALTH_STORAGE);
        state.write_enabled = log.ready && !state.unknown_slots && !state.invalid_slots &&
                              edm_flash_log_write_request == FLASH_WRITE_MAGIC;
        if (EDM_FlashPollTestRequest(&flash, &result)) state.selftest = (uint8_t)result;
        if (xQueueReceive(storage_requests, &request, pdMS_TO_TICKS(50)) != pdPASS) continue;
        if (request.command != 0) {
            storage_reply(&log, &request);
        } else {
            if (!log.ready || state.unknown_slots || state.invalid_slots) {
                ++state.storage_unavailable;
                state.record_result = RECORD_UNAVAILABLE;
                state.record_error = 0;
            } else if (edm_flash_log_write_request != FLASH_WRITE_MAGIC) {
                ++state.write_denied;
                state.record_result = RECORD_DISABLED;
                state.record_error = 0;
            } else {
                state.record_writing = 1;
                result = FlashLog_Append(&log, &capture.event);
                state.record_error = (uint8_t)result;
                if (result == W25Q_OK) {
                    ++state.saved;
                    state.record_result = RECORD_SAVED;
                } else {
                    record_storage_error(result);
                    state.record_result = RECORD_FAILED;
                    /* An uncertain slot requires a fresh scan and explicit authorization. */
                    edm_flash_log_write_request = 0;
                    state.write_enabled = 0;
                }
                update_slot_counts(&log);
                state.record_writing = 0;
            }
            event_owned = 0;
        }
    }
}

static HAL_StatusTypeDef start_uart_rx(void)
{
    return HAL_UART_Receive_DMA(&huart1, (uint8_t *)uart_buffer, sizeof(uart_buffer));
}

static void init_uart_dma(void)
{
    __HAL_RCC_DMA1_CLK_ENABLE();
    uart_rx_dma.Instance = DMA1_Channel5;
    uart_rx_dma.Init.Direction = DMA_PERIPH_TO_MEMORY;
    uart_rx_dma.Init.PeriphInc = DMA_PINC_DISABLE;
    uart_rx_dma.Init.MemInc = DMA_MINC_ENABLE;
    uart_rx_dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    uart_rx_dma.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    uart_rx_dma.Init.Mode = DMA_CIRCULAR;
    uart_rx_dma.Init.Priority = DMA_PRIORITY_HIGH;
    if (HAL_DMA_Init(&uart_rx_dma) != HAL_OK) Error_Handler();
    __HAL_LINKDMA(&huart1, hdmarx, uart_rx_dma);
    uart_tx_dma.Instance = DMA1_Channel4;
    uart_tx_dma.Init = uart_rx_dma.Init;
    uart_tx_dma.Init.Direction = DMA_MEMORY_TO_PERIPH;
    uart_tx_dma.Init.Mode = DMA_NORMAL;
    if (HAL_DMA_Init(&uart_tx_dma) != HAL_OK) Error_Handler();
    __HAL_LINKDMA(&huart1, hdmatx, uart_tx_dma);
    HAL_NVIC_SetPriority(DMA1_Channel4_IRQn, 6, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel4_IRQn);
    HAL_NVIC_SetPriority(DMA1_Channel5_IRQn, 6, 0);
    HAL_NVIC_SetPriority(USART1_IRQn, 6, 0);
    if (start_uart_rx() != HAL_OK) Error_Handler();
    HAL_NVIC_EnableIRQ(DMA1_Channel5_IRQn);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}

void App_UartTxDmaIrq(void)
{
    HAL_DMA_IRQHandler(&uart_tx_dma);
}

void App_UartDmaIrq(void)
{
    HAL_DMA_IRQHandler(&uart_rx_dma);
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart)
{
    if (uart == &huart1) ++uart_rx_wraps;
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
    if (uart != &huart1) return;
    ++state.uart_errors;
    if (uart->RxState == HAL_UART_STATE_READY) {
        __HAL_UART_CLEAR_OREFLAG(uart);
        uart_rx_wraps = 0;
        ++uart_rx_epoch;
        if (start_uart_rx() != HAL_OK) ++state.uart_errors;
    }
}

static void uart_start_tx(const Message *message)
{
    unsigned length = Protocol_Encode(message, uart_tx_buffer);
    if (HAL_UART_Transmit_DMA(&huart1, uart_tx_buffer, (uint16_t)length) != HAL_OK) {
        taskENTER_CRITICAL();
        ++state.uart_errors;
        taskEXIT_CRITICAL();
    }
}

static void uart_reply_enqueue(const Message *message)
{
    /* Host commands are stop-and-wait. One pending reply can wait for live TX. */
    if (uart_reply_waiting) {
        taskENTER_CRITICAL();
        ++state.uart_errors;
        taskEXIT_CRITICAL();
        return;
    }
    uart_reply = *message;
    uart_reply_waiting = 1;
}

static void status_reply(Message *reply)
{
    Wire_Put32(reply->payload + 1, state.samples);
    Wire_Put16(reply->payload + 5, state.temperature);
    Wire_Put16(reply->payload + 7, state.light);
    Wire_Put16(reply->payload + 9, state.pot);
    Wire_Put16(reply->payload + 11, state.threshold);
    reply->payload[13] = state.alarm;
    reply->payload[14] = state.flash_ready;
    reply->payload[15] = state.write_enabled;
    reply->payload[16] = state.selftest;
    reply->payload[17] = state.valid_slots;
    reply->payload[18] = state.invalid_slots;
    reply->payload[19] = state.unknown_slots;
    reply->payload[20] = EVENT_SLOT_COUNT;
    Wire_Put16(reply->payload + 21, EVENT_SAMPLE_COUNT);
    reply->payload[23] = state.jedec[0];
    reply->payload[24] = state.jedec[1];
    reply->payload[25] = state.jedec[2];
    reply->length = 26;
}

static void stats_reply(Message *reply)
{
    Wire_Put32(reply->payload + 1, state.sample_errors);
    Wire_Put32(reply->payload + 5, state.overruns);
    Wire_Put32(reply->payload + 9, state.dropped);
    Wire_Put32(reply->payload + 13, state.saved);
    Wire_Put32(reply->payload + 17, state.storage_errors);
    Wire_Put32(reply->payload + 21, state.uart_errors);
    Wire_Put32(reply->payload + 25, state.frame_errors);
    Wire_Put16(reply->payload + 29, (uint16_t)xPortGetMinimumEverFreeHeapSize());
    Wire_Put16(reply->payload + 31, sensor_handle ? uxTaskGetStackHighWaterMark(sensor_handle) : 0);
    Wire_Put16(reply->payload + 33, storage_handle ? uxTaskGetStackHighWaterMark(storage_handle) : 0);
    Wire_Put16(reply->payload + 35, uxTaskGetStackHighWaterMark(ui_handle));
    Wire_Put16(reply->payload + 37, (uint16_t)state.i2c_wait_ms);
    reply->payload[39] = state.oled_errors > 255U ? 255U : (uint8_t)state.oled_errors;
    Wire_Put16(reply->payload + 40, (uint16_t)state.oled_hold_ms);
    Wire_Put16(reply->payload + 42, state.sample_min_ms);
    Wire_Put16(reply->payload + 44, state.sample_max_ms);
    Wire_Put32(reply->payload + 46, state.write_denied);
    Wire_Put32(reply->payload + 50, state.storage_unavailable);
    Wire_Put32(reply->payload + 54, state.storage_io_errors);
    reply->payload[58] = state.last_storage_result;
    reply->length = 59;
}

static void health_reply(Message *reply)
{
    uint32_t now = HAL_GetTick();
    unsigned i;
    taskENTER_CRITICAL();
    Wire_Put32(reply->payload + 1, reset_flags);
    reply->payload[5] = Health_AliveMask(now, task_progress, tasks_started);
    reply->payload[6] = latest_ready;
    Wire_Put32(reply->payload + 7, latest_sample.time_ms);
    for (i = 0; i < 6; ++i)
        Wire_Put16(reply->payload + 11 + i * 2U, (uint16_t)latest_sample.axes[i]);
    Wire_Put32(reply->payload + 23, state.adc_errors);
    Wire_Put32(reply->payload + 27, state.i2c_errors);
    Wire_Put32(reply->payload + 31, state.i2c_recoveries);
    Wire_Put32(reply->payload + 35, state.rx_overflows);
    Wire_Put32(reply->payload + 39, latest_ready ? now - latest_sample.time_ms : 0);
    Wire_Put32(reply->payload + 43, state.storage_queue_drops);
    Wire_Put32(reply->payload + 47, state.storage_verify_errors);
    taskEXIT_CRITICAL();
    reply->length = 51;
}

static void set_stream(uint8_t enabled)
{
    taskENTER_CRITICAL();
    if (enabled != stream_enabled) {
        stream_count = 0;
        stream_head = 0;
        stream_enabled = enabled;
    }
    taskEXIT_CRITICAL();
}

static void send_stream(Message *message)
{
    if (!stream_enabled || uart_reply_waiting || huart1.gState != HAL_UART_STATE_READY) return;
    if (HAL_GetTick() - stream_last_request >= STREAM_LEASE_MS) {
        set_stream(0);
        return;
    }
    taskENTER_CRITICAL();
    if (stream_count == 0) {
        taskEXIT_CRITICAL();
        return;
    }
    memcpy(message->payload, stream_queue[stream_head], STREAM_PAYLOAD_BYTES);
    stream_head = (stream_head + 1U) % STREAM_QUEUE_DEPTH;
    --stream_count;
    taskEXIT_CRITICAL();
    message->command = STREAM_FRAME;
    message->id = 0;
    message->length = STREAM_PAYLOAD_BYTES;
    uart_start_tx(message);
}

static uint8_t sensor_state(uint32_t now)
{
    if (!latest_ready) return now < 1500U ? SENSOR_STARTING : SENSOR_FAULT;
    return now - latest_sample.time_ms > SENSOR_STALE_MS ? SENSOR_FAULT : SENSOR_RUNNING;
}

static uint8_t record_activity(void)
{
    if (state.record_writing) return RECORD_WRITING;
    if (event_owned) return RECORD_PENDING;
    return recording_capture ? RECORD_CAPTURING : RECORD_NONE;
}

static void user_status_reply(Message *reply)
{
    uint32_t now;
    taskENTER_CRITICAL();
    now = HAL_GetTick();
    Wire_Put32(reply->payload + 1, now);
    reply->payload[5] = sensor_state(now);
    reply->payload[6] = record_activity();
    reply->payload[7] = state.record_result;
    reply->payload[8] = state.record_error;
    reply->payload[9] = adc_valid;
    Wire_Put32(reply->payload + 10, state.sample_gaps);
    Wire_Put32(reply->payload + 14, state.max_sample_gap_ms);
    reply->payload[18] = state.write_enabled;
    reply->payload[19] = stream_enabled;
    taskEXIT_CRITICAL();
    reply->length = 20;
}

static void uart_request(const Message *request, uint8_t *pending)
{
    Message reply = {0};
    reply.command = request->command | 0x80U;
    reply.id = request->id;
    reply.length = 1;
    stream_last_request = HAL_GetTick();
    if (request->command == CMD_STREAM && request->length == 1 && request->payload[0] <= 1U) {
        set_stream(request->payload[0]);
    } else if (request->command == CMD_STREAM_INFO && request->length == 0) {
        taskENTER_CRITICAL();
        reply.payload[1] = stream_enabled;
        Wire_Put32(reply.payload + 2, stream_drop_count);
        taskEXIT_CRITICAL();
        Wire_Put16(reply.payload + 6, SAMPLE_PERIOD_MS);
        Wire_Put32(reply.payload + 8, W25Q80_CAPACITY);
        Wire_Put16(reply.payload + 12, MPU6500_ACCEL_LSB_PER_G);
        Wire_Put16(reply.payload + 14, MPU6500_GYRO_LSB_PER_DPS);
        reply.length = 16;
    } else if (request->command == CMD_USER_STATUS && request->length == 0) {
        user_status_reply(&reply);
    } else if (request->command == CMD_RECORD && request->length == 1 &&
               request->payload[0] == 0U) {
        ++record_policy_generation;
        edm_flash_log_write_request = 0;
        state.write_enabled = 0;
#if EDM_ENABLE_SERIAL_TEST
    } else if (request->command == CMD_TEST_EVENT && request->length == 4 &&
               Wire_Get32(request->payload) == SYNTHETIC_EVENT_MAGIC) {
        if (record_activity() != RECORD_NONE || edm_synthetic_event_request != 0U)
            reply.payload[0] = REPLY_BUSY;
        else
            edm_synthetic_event_request = SYNTHETIC_EVENT_MAGIC;
#endif
    } else if (request->command == CMD_RECORD && request->length == 1 &&
               request->payload[0] == 1U && state.write_enabled) {
        /* A repeated request after a lost ACK is idempotent. */
    } else if (request->command == CMD_STATUS && request->length == 0) {
        taskENTER_CRITICAL();
        status_reply(&reply);
        taskEXIT_CRITICAL();
    } else if (request->command == CMD_STATS && request->length == 0) {
        stats_reply(&reply);
    } else if (request->command == CMD_HEALTH && request->length == 0) {
        health_reply(&reply);
    } else if (request->command == CMD_DEBUG && request->length == 0) {
        const char *diagnostic = "Flash scan pending or failed";
        if (state.flash_ready) diagnostic = state.write_enabled ? "Flash event writes armed" : "Flash event writes disarmed";
        if (state.selftest != 0xFFU) diagnostic = state.selftest == W25Q_OK ? "Flash self-test PASS" : "Flash self-test FAIL; see status";
        reply.length = (uint8_t)(1U + strlen(diagnostic));
        memcpy(reply.payload + 1, diagnostic, reply.length - 1U);
    } else if ((request->command == CMD_LIST && request->length == 1 &&
                request->payload[0] < EVENT_SLOT_COUNT) ||
               (request->command == CMD_READ && request->length == 6) ||
               (request->command == CMD_VERIFY && request->length == 4) ||
               (request->command == CMD_RECORD && request->length == 1 && request->payload[0] == 1U)) {
        Message storage_request = *request;
        if (request->command == CMD_RECORD)
            Wire_Put32(storage_request.payload + 1, record_policy_generation);
        if (!*pending && xQueueSend(storage_requests, &storage_request, 0) == pdPASS) {
            *pending = 1;
            return;
        }
        reply.payload[0] = REPLY_BUSY;
    } else {
        reply.payload[0] = REPLY_INVALID;
    }
    uart_reply_enqueue(&reply);
}

static void text16(char line[16], const char *text)
{
    unsigned length = strlen(text);
    if (length > 16U) length = 16U;
    memset(line, ' ', 16);
    memcpy(line, text, length);
}

static void integer_digits(char *text, unsigned digits, unsigned value)
{
    while (digits != 0U) {
        text[--digits] = (char)('0' + value % 10U);
        value /= 10U;
    }
}

static void motion_text(char line[16], const char *title, uint32_t raw)
{
    uint32_t mg = (raw * 1000UL + MPU6500_ACCEL_LSB_PER_G / 2U) / MPU6500_ACCEL_LSB_PER_G;
    text16(line, title);
    integer_digits(line + 4, 2, mg / 1000U);
    line[6] = '.';
    integer_digits(line + 7, 3, mg % 1000U);
    line[11] = 'G';
}

static void temperature_text(char line[16], uint16_t raw, uint8_t valid)
{
    text16(line, "TEMP UNCAL");
    if (!valid || raw <= 2U || raw >= 4093U) {
        text16(line, "TEMP INVALID");
        return;
    }
#if OLED_NTC_SERIES_OHMS > 0 && OLED_NTC_R25_OHMS > 0 && OLED_NTC_B_K > 0
    {
        float ratio = (float)raw / (4095U - raw);
        float resistance = OLED_NTC_SERIES_OHMS * (OLED_NTC_LOW_SIDE ? ratio : 1.0f / ratio);
        float inverse = 1.0f / 298.15f + logf(resistance / OLED_NTC_R25_OHMS) / OLED_NTC_B_K;
        float tenths = (1.0f / inverse - 273.15f) * 10.0f + OLED_NTC_OFFSET_TENTHS;
        unsigned magnitude;
        if (!(tenths >= -999.0f && tenths <= 9999.0f)) {
            text16(line, "TEMP OUT RANGE");
            return;
        }
        text16(line, "TEMP       C");
        line[5] = tenths < 0 ? '-' : ' ';
        magnitude = (unsigned)(tenths < 0 ? -tenths + 0.5f : tenths + 0.5f);
        integer_digits(line + 6, 3, magnitude / 10U);
        line[9] = '.';
        integer_digits(line + 10, 1, magnitude % 10U);
    }
#endif
}

static void oled_status(unsigned page, char line[16], uint32_t now)
{
    static const char *const record_text[] = {
        "REC NO EVENT", "REC CAPTURING", "REC QUEUED", "REC WRITING", "REC SAVED",
        "REC FAILED", "REC SAVE OFF", "REC UNAVAILABLE", "REC DROPPED"
    };
    uint8_t activity;
    uint32_t metric = state.motion_metric;
    switch (page) {
    case 0: text16(line, "EDM MONITOR"); break;
    case 1: temperature_text(line, state.temperature, adc_valid & 1U); break;
    case 2:
        text16(line, (adc_valid & 2U) ? "LIGHT UNCAL" : "LIGHT INVALID");
#if OLED_LIGHT_DARK_ADC >= 0 && OLED_LIGHT_BRIGHT_ADC >= 0 && OLED_LIGHT_DARK_ADC != OLED_LIGHT_BRIGHT_ADC
        if (adc_valid & 2U) {
            int percent = ((int)state.light - OLED_LIGHT_DARK_ADC) * 100 /
                          (OLED_LIGHT_BRIGHT_ADC - OLED_LIGHT_DARK_ADC);
            text16(line, "LIGHT    %");
            integer_digits(line + 6, 3, percent < 0 ? 0U : percent > 100 ? 100U : (unsigned)percent);
        }
#endif
        break;
    case 3: motion_text(line, "MOT", metric); break;
    case 4: motion_text(line, "THR", state.threshold); break;
    case 5:
        activity = sensor_state(now);
        text16(line, activity == SENSOR_STARTING ? "WAIT FOR IMU" :
                     activity == SENSOR_FAULT ? "IMU FAULT" :
                     state.alarm ? "MOTION ALARM" :
                     metric * 100U >= state.threshold * MOTION_NEAR_PERCENT ? "NEAR THRESHOLD" :
                     "STATE NORMAL");
        break;
    case 6:
        activity = record_activity();
        text16(line, record_text[activity != RECORD_NONE ? activity : state.record_result]);
        break;
    default:
        text16(line, stream_enabled ? (state.write_enabled ? "LIVE SAVE ON" : "LIVE SAVE OFF") :
                     state.write_enabled ? "LOCAL SAVE ON" : "LOCAL SAVE OFF");
        break;
    }
}

static void show_led(uint32_t now)
{
    uint32_t phase;
    uint8_t lit;
    if (sensor_state(now) == SENSOR_FAULT) {
        phase = now % 1500U;
        lit = phase < 100U || (phase >= 200U && phase < 300U);
    } else if (state.alarm) {
        lit = now % 200U < 100U;
    } else {
        lit = now % 1000U < 500U;
    }
    HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, lit ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

void App_UiTask(void)
{
    Oled oled = {&hi2c1, 0};
    Message message;
    uint32_t now, elapsed, next_oled = 0, rx_epoch = 0;
    uint32_t rx_produced, tail = 0, wraps, last_watchdog = 0;
    uint8_t pending = 0, column = 0, page = 0, oled_valid = 0;
    static char displayed[8][16];
    char line[16];
    unsigned budget, remaining;
    int parsed, oled_ready = 0;
    UBaseType_t base_priority;

    ui_handle = xTaskGetCurrentTaskHandle();
    base_priority = uxTaskPriorityGet(NULL);
    init_uart_dma();
    for (;;) {
        mark_progress(HEALTH_UI);
        now = HAL_GetTick();
#if EDM_ENABLE_WATCHDOG
        if (edm_watchdog_test_request == UART_PAUSE_TEST_MAGIC &&
            edm_flash_log_write_request == 0U) {
            /* On-board DMA overflow test with a bounded consumer pause. */
            edm_watchdog_test_request = 0;
            vTaskDelay(pdMS_TO_TICKS(1200U));
            now = HAL_GetTick();
        }
        if (now - last_watchdog >= 100U) {
            last_watchdog = now;
            if (Health_AliveMask(now, task_progress, tasks_started) == HEALTH_ALL)
                IWDG->KR = 0xAAAAU;
        }
#else
        (void)last_watchdog;
#endif
        show_led(now);
        if (!uart_reply_waiting && xQueueReceive(storage_replies, &message, 0) == pdPASS) {
            pending = 0;
            uart_reply_enqueue(&message);
        }
        if (rx_epoch != uart_rx_epoch) {
            rx_epoch = uart_rx_epoch;
            tail = 0;
            parser.used = 0;
        }
        /* DMA keeps receiving through the STM32F1 I2C global IRQ mask. */
        wraps = uart_rx_wraps;
        remaining = __HAL_DMA_GET_COUNTER(&uart_rx_dma);
        rx_produced = wraps * sizeof(uart_buffer) + (sizeof(uart_buffer) - remaining);
        if (wraps != uart_rx_wraps || rx_epoch != uart_rx_epoch || (int32_t)(rx_produced - tail) < 0)
            rx_produced = tail;
        if (rx_produced - tail > sizeof(uart_buffer)) {
            ++state.rx_overflows;
            parser.used = 0;
            tail = rx_produced;
        }
        budget = 64;
        while (!uart_reply_waiting && tail != rx_produced && budget-- != 0U) {
            if (rx_epoch != uart_rx_epoch) break;
            parsed = Protocol_Feed(&parser, uart_buffer[tail % sizeof(uart_buffer)], now, &message);
            ++tail;
            if (parsed > 0) uart_request(&message, &pending);
            if (parsed < 0) ++state.frame_errors;
        }
        if (uart_reply_waiting && huart1.gState == HAL_UART_STATE_READY) {
            uart_start_tx(&uart_reply);
            uart_reply_waiting = 0;
        } else {
            send_stream(&message);
        }
        if (!oled_ready && sensor_state(now) == SENSOR_RUNNING &&
            (int32_t)(now - next_oled) >= 0 && xSemaphoreTake(i2c_mutex, 0) == pdPASS) {
            oled_ready = OLED_Init(&oled) == HAL_OK;
            if (!oled_ready) {
                ++state.oled_errors;
                next_oled = now + 1000U;
            }
            xSemaphoreGive(i2c_mutex);
        }
        if (oled_ready && (int32_t)(now - next_oled) >= 0) {
            if (column == 0) oled_status(page, line, now);
            if (column == 0 && (oled_valid & (1U << page)) &&
                memcmp(displayed[page], line, sizeof(line)) == 0) {
                page = (page + 1U) % 8U;
                if (page == 0) next_oled = now + OLED_REFRESH_MS;
            } else if (xSemaphoreTake(i2c_mutex, 0) == pdPASS) {
                HAL_StatusTypeDef result = HAL_BUSY;
                now = HAL_GetTick();
                /* Keep each short open-drain transfer at least at Storage priority
                 * so a CRC scan cannot strand a lower-priority I2C master. */
                vTaskPrioritySet(NULL, uxTaskPriorityGet(storage_handle));
                if (__HAL_I2C_GET_FLAG(&hi2c1, I2C_FLAG_BUSY) == RESET)
                    result = OLED_DrawTextSegment(&oled, page, column, line);
                if (result != HAL_OK) recover_i2c_if_busy();
                elapsed = HAL_GetTick() - now;
                if (elapsed > state.oled_hold_ms) state.oled_hold_ms = elapsed;
                xSemaphoreGive(i2c_mutex);
                vTaskPrioritySet(NULL, base_priority);
                if (result != HAL_OK) {
                    ++state.oled_errors;
                    oled_valid &= (uint8_t)~(1U << page);
                    column = 0;
                    next_oled = now + 1000U;
                } else {
                    column += 16;
                    if (column == 128) {
                        memcpy(displayed[page], line, sizeof(line));
                        oled_valid |= (uint8_t)(1U << page);
                        column = 0;
                        page = (page + 1U) % 8U;
                        if (page == 0) next_oled = now + OLED_REFRESH_MS;
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(UI_PERIOD_MS));
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    (void)name;
    Error_Handler();
}

/* USER CODE END Application */
