/* USER CODE BEGIN Header */
/**
 ******************************************************************************
 * @file           : main.c
 * @brief          : Main program body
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
#include "main.h"
#include "cmsis_os.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include "display_driver.h"
#include "display_module.h"
#include "ugui.h"
#include "step_counter.h"
#include "accelerometer_driver.h"
#include "ir_sensor.h"
#include "pulse_meter.h"
#include "uart_comm.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define FLAG_MEASURE_TICK  0x0001U  // TIM6 -> MeasureManagerT: next 10 ms sample
#define FLAG_STEP_RESET    0x0002U  // Reset button (EXTI0) -> MeasureManagerT

#define DISPLAY_REFRESH_MS    1000u  // Redraw period without new messages (clock)
#define BTN_DEBOUNCE_MS       200u   // Ignore further edges of a button for 200 ms after a press

#define TICKS_PER_SEC          100u                         // TIM6 tick: 10 ms
#define LOG_STEP_PERIOD_TICKS  (10u * 60u * TICKS_PER_SEC)  // Step log: every 10 min
#define LOG_HR_PERIOD_TICKS    (20u * TICKS_PER_SEC)        // Heart rate log: every 20 s during a measurement

#define PULSE_GRAPH_DIV        4u    // Live pulse graph: every 4th 10 ms tick -> 25 samples/s (~5 s on screen)
#define PULSE_GRAPH_REFRESH_MS 100u  // Pulse screen redraw period (~10 frames/s)
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;

RTC_HandleTypeDef hrtc;

TIM_HandleTypeDef htim6;

UART_HandleTypeDef huart2;
DMA_HandleTypeDef hdma_usart2_rx;

/* Definitions for defaultTask */
osThreadId_t defaultTaskHandle;
const osThreadAttr_t defaultTask_attributes = {
  .name = "defaultTask",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityBelowNormal,
};
/* Definitions for MeasureManagerT */
osThreadId_t MeasureManagerTHandle;
const osThreadAttr_t MeasureManagerT_attributes = {
  .name = "MeasureManagerT",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityNormal,
};
/* Definitions for DisplayTask */
osThreadId_t DisplayTaskHandle;
const osThreadAttr_t DisplayTask_attributes = {
  .name = "DisplayTask",
  .stack_size = 512 * 4,
  .priority = (osPriority_t) osPriorityBelowNormal,
};
/* Definitions for displayQueue */
osMessageQueueId_t displayQueueHandle;
const osMessageQueueAttr_t displayQueue_attributes = {
  .name = "displayQueue"
};
/* Definitions for mutexI2c */
osMutexId_t mutexI2cHandle;
const osMutexAttr_t mutexI2c_attributes = {
  .name = "mutexI2c"
};
/* USER CODE BEGIN PV */
// 10 ms tick counter, advanced in the TIM6 interrupt. Time base for logging:
// it never loses ticks, even if MeasureManagerT is delayed (e.g. waiting for the I2C mutex)
volatile uint32_t g_tick_10ms = 0u;

// Live pulse graph ring buffer: written by MeasureManagerT, read by DisplayTask
static int16_t s_pulse_graph[PULSE_GRAPH_WIDTH];
static uint16_t s_pulse_graph_head = 0u;  // Write pointer: index of the next sample
static uint16_t s_pulse_graph_count = 0u; // Number of valid samples
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_TIM6_Init(void);
static void MX_I2C1_Init(void);
static void MX_RTC_Init(void);
void StartDefaultTask(void *argument);
void StartMeasureManagerTask(void *argument);
void StartDisplayTask(void *argument);

/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
/*******************************************************************************
 ********************** PLATFORM SPECIFIC PORT FUNCTIONS ***********************
 ******************************************************************************/
int port_i2c_transmit(uint16_t dev_addr, uint16_t mem_addr,
		uint16_t mem_addr_size, uint8_t *pdata, uint16_t size, uint32_t timeout) {
	// I2C1 is shared between tasks (display, accelerometer, IR sensor) -> serialize access
	if (osMutexAcquire(mutexI2cHandle, osWaitForever) != osOK)
		return HAL_BUSY;
	int ret = HAL_I2C_Mem_Write(&hi2c1, dev_addr, mem_addr, mem_addr_size,
			pdata, size, timeout);
	osMutexRelease(mutexI2cHandle);
	return ret;
}

int port_i2c_receive(uint16_t dev_addr, uint16_t mem_addr,
		uint16_t mem_addr_size, uint8_t *pdata, uint16_t size, uint32_t timeout) {
	// I2C1 is shared between tasks (display, accelerometer, IR sensor) -> serialize access
	if (osMutexAcquire(mutexI2cHandle, osWaitForever) != osOK)
		return HAL_BUSY;
	int ret = HAL_I2C_Mem_Read(&hi2c1, dev_addr, mem_addr, mem_addr_size, pdata,
			size, timeout);
	osMutexRelease(mutexI2cHandle);
	return ret;
}
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
	if (huart->Instance == USART2) {
		UartComm_RxCharReceived(g_uart_rx_char[0u]);
	}
}

void port_time_delay(uint32_t delay_ms) {
//  HAL_Delay(delay_ms);
	osDelay(delay_ms);
}

uint32_t get_systick(void) {
	return HAL_GetTick();
}

/*******************************************************************************
 ************************** LIVE PULSE GRAPH BUFFER *****************************
 ******************************************************************************/
// The scheduler is locked only for the short buffer update / copy, so the display never sees a half-updated buffer
static void pulse_graph_push(float value) {
	if (value > 32767.0f) {
		value = 32767.0f;
	} else if (value < -32768.0f) {
		value = -32768.0f;
	}

	osKernelLock();
	s_pulse_graph[s_pulse_graph_head] = (int16_t) value;
	s_pulse_graph_head = (uint16_t) ((s_pulse_graph_head + 1u)
			% PULSE_GRAPH_WIDTH);
	if (s_pulse_graph_count < PULSE_GRAPH_WIDTH) {
		s_pulse_graph_count++;
	}
	osKernelUnlock();
}

static void pulse_graph_clear(void) {
	osKernelLock();
	s_pulse_graph_head = 0u;
	s_pulse_graph_count = 0u;
	osKernelUnlock();
}

// Copies the samples from the oldest to the newest into dst (PULSE_GRAPH_WIDTH elements), returns their number
static uint16_t pulse_graph_copy(int16_t *dst) {
	osKernelLock();
	uint16_t count = s_pulse_graph_count;
	uint16_t oldest = (uint16_t) ((s_pulse_graph_head + PULSE_GRAPH_WIDTH
			- count) % PULSE_GRAPH_WIDTH);
	for (uint16_t i = 0u; i < count; i++) {
		dst[i] = s_pulse_graph[(oldest + i) % PULSE_GRAPH_WIDTH];
	}
	osKernelUnlock();
	return count;
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  MX_USART2_UART_Init();
  MX_TIM6_Init();
  MX_I2C1_Init();
  MX_RTC_Init();
  /* USER CODE BEGIN 2 */
	HAL_TIM_Base_Start_IT(&htim6);
	HAL_UART_Receive_DMA(&huart2, g_uart_rx_char, 1u);
	UartComm_LoadDummyData();
  /* USER CODE END 2 */

  /* Init scheduler */
  osKernelInitialize();
  /* Create the mutex(es) */
  /* creation of mutexI2c */
  mutexI2cHandle = osMutexNew(&mutexI2c_attributes);

  /* USER CODE BEGIN RTOS_MUTEX */
	/* add mutexes, ... */
  /* USER CODE END RTOS_MUTEX */

  /* USER CODE BEGIN RTOS_SEMAPHORES */
	/* add semaphores, ... */
  /* USER CODE END RTOS_SEMAPHORES */

  /* USER CODE BEGIN RTOS_TIMERS */
	/* start timers, add new ones, ... */
  /* USER CODE END RTOS_TIMERS */

  /* Create the queue(s) */
  /* creation of displayQueue */
  displayQueueHandle = osMessageQueueNew (8, sizeof(s_disp_msg_t), &displayQueue_attributes);

  /* USER CODE BEGIN RTOS_QUEUES */

  /* USER CODE END RTOS_QUEUES */

  /* Create the thread(s) */
  /* creation of defaultTask */
  defaultTaskHandle = osThreadNew(StartDefaultTask, NULL, &defaultTask_attributes);

  /* creation of MeasureManagerT */
  MeasureManagerTHandle = osThreadNew(StartMeasureManagerTask, NULL, &MeasureManagerT_attributes);

  /* creation of DisplayTask */
  DisplayTaskHandle = osThreadNew(StartDisplayTask, NULL, &DisplayTask_attributes);

  /* USER CODE BEGIN RTOS_THREADS */
	/* add threads, ... */
  /* USER CODE END RTOS_THREADS */

  /* USER CODE BEGIN RTOS_EVENTS */
	/* add events, ... */
  /* USER CODE END RTOS_EVENTS */

  /* Start scheduler */
  osKernelStart();

  /* We should never get here as control is now taken by the scheduler */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
	while (1) {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
	}
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure LSE Drive Capability
  */
  HAL_PWR_EnableBkUpAccess();
  __HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_LOW);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI|RCC_OSCILLATORTYPE_LSE;
  RCC_OscInitStruct.LSEState = RCC_LSE_ON;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = 64;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 1;
  RCC_OscInitStruct.PLL.PLLN = 10;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV7;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.Timing = 0x00F12981;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief RTC Initialization Function
  * @param None
  * @retval None
  */
static void MX_RTC_Init(void)
{

  /* USER CODE BEGIN RTC_Init 0 */

  /* USER CODE END RTC_Init 0 */

  RTC_TimeTypeDef sTime = {0};
  RTC_DateTypeDef sDate = {0};

  /* USER CODE BEGIN RTC_Init 1 */

  /* USER CODE END RTC_Init 1 */

  /** Initialize RTC Only
  */
  hrtc.Instance = RTC;
  hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
  hrtc.Init.AsynchPrediv = 127;
  hrtc.Init.SynchPrediv = 255;
  hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
  hrtc.Init.OutPutRemap = RTC_OUTPUT_REMAP_NONE;
  hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
  hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
  if (HAL_RTC_Init(&hrtc) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN Check_RTC_BKUP */

  /* USER CODE END Check_RTC_BKUP */

  /** Initialize RTC and set the Time and Date
  */
  sTime.Hours = 0;
  sTime.Minutes = 0;
  sTime.Seconds = 0;
  sTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
  sTime.StoreOperation = RTC_STOREOPERATION_RESET;
  if (HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BIN) != HAL_OK)
  {
    Error_Handler();
  }
  sDate.WeekDay = RTC_WEEKDAY_THURSDAY;
  sDate.Month = RTC_MONTH_JANUARY;
  sDate.Date = 1;
  sDate.Year = 26;

  if (HAL_RTC_SetDate(&hrtc, &sDate, RTC_FORMAT_BIN) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN RTC_Init 2 */

  /* USER CODE END RTC_Init 2 */

}

/**
  * @brief TIM6 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM6_Init(void)
{

  /* USER CODE BEGIN TIM6_Init 0 */

  /* USER CODE END TIM6_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM6_Init 1 */

  /* USER CODE END TIM6_Init 1 */
  htim6.Instance = TIM6;
  htim6.Init.Prescaler = 7999;
  htim6.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim6.Init.Period = 99;
  htim6.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_Base_Init(&htim6) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim6, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM6_Init 2 */

  /* USER CODE END TIM6_Init 2 */

}

/**
  * @brief USART2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART2_UART_Init(void)
{

  /* USER CODE BEGIN USART2_Init 0 */

  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */

  /* USER CODE END USART2_Init 1 */
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  huart2.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart2.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART2_Init 2 */

  /* USER CODE END USART2_Init 2 */

}

/**
  * Enable DMA controller clock
  */
static void MX_DMA_Init(void)
{

  /* DMA controller clock enable */
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* DMA interrupt init */
  /* DMA1_Channel6_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Channel6_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(DMA1_Channel6_IRQn);

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(LD4_GPIO_Port, LD4_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : B1_Pin */
  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : Reset_btn_Pin Disp_Switch_btn_Pin */
  GPIO_InitStruct.Pin = Reset_btn_Pin|Disp_Switch_btn_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pin : LD4_Pin */
  GPIO_InitStruct.Pin = LD4_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LD4_GPIO_Port, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI0_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(EXTI0_IRQn);

  HAL_NVIC_SetPriority(EXTI1_IRQn, 5, 0);
  HAL_NVIC_EnableIRQ(EXTI1_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
/**
 * @brief  EXTI callback for the buttons (falling edge = press, pull-up active)
 * @note   Runs in interrupt context: only non-blocking RTOS calls (timeout 0)
 * @param  GPIO_Pin: pin that triggered the interrupt
 */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin) {
	static uint32_t last_reset_press = 0;   // Separate debounce time per button
	static uint32_t last_switch_press = 0;
	uint32_t now = HAL_GetTick();

	if (GPIO_Pin == Reset_btn_Pin) {
		// Debounce: ignore bounces / repeated edges, and accept only if the pin is really low
		if (((now - last_reset_press) < BTN_DEBOUNCE_MS)
				|| (HAL_GPIO_ReadPin(Reset_btn_GPIO_Port, Reset_btn_Pin)
						!= GPIO_PIN_RESET))
			return;
		last_reset_press = now;

		// step_hnd belongs to MeasureManagerT -> let the task do the reset
		osThreadFlagsSet(MeasureManagerTHandle, FLAG_STEP_RESET);
	} else if (GPIO_Pin == Disp_Switch_btn_Pin) {
		if (((now - last_switch_press) < BTN_DEBOUNCE_MS)
				|| (HAL_GPIO_ReadPin(Disp_Switch_btn_GPIO_Port,
				Disp_Switch_btn_Pin) != GPIO_PIN_RESET))
			return;
		last_switch_press = now;

		// Only the display cares about the mode -> send directly to its queue
		s_disp_msg_t msg = { DISP_MSG_MODE_NEXT, 0 };
		osMessageQueuePut(displayQueueHandle, &msg, 0, 0);
	}
}

/* USER CODE END 4 */

/* USER CODE BEGIN Header_StartDefaultTask */
/**
 * @brief  Function implementing the defaultTask thread.
 * @param  argument: Not used
 * @retval None
 */
/* USER CODE END Header_StartDefaultTask */
void StartDefaultTask(void *argument)
{
  /* USER CODE BEGIN 5 */
	/* Infinite loop */
	for (;;) {
		UartComm_Process();
		osDelay(1);
	}
  /* USER CODE END 5 */
}

/* USER CODE BEGIN Header_StartMeasureManagerTask */
/**
 * @brief Function implementing the MeasureManagerT thread.
 * @param argument: Not used
 * @retval None
 */
/* USER CODE END Header_StartMeasureManagerTask */
void StartMeasureManagerTask(void *argument)
{
  /* USER CODE BEGIN StartMeasureManagerTask */
	s_step_counter_handle_t step_hnd;
	init_step_counter(&step_hnd);
	init_accelerometer();

	s_pulse_meter_handle_t pulse_hnd;
	init_pulse_meter(&pulse_hnd);
	init_ir_sensor();

	uint32_t last_steps = UINT32_MAX; // Force sending the first values to the display
	uint32_t last_bpm = UINT32_MAX;
	uint32_t last_log_total = UINT32_MAX;
	s_disp_msg_t msg;

	// Step logging: running total since power-on, only ever increases (the reset button does not touch it).
	// The PC app computes the steps per window/hour from the difference of consecutive records.
	uint32_t prev_total_steps = 0u;
	uint32_t log_total_steps = 0u;
	uint32_t step_log_start = g_tick_10ms;

	// Heart rate logging: every 20 s while a measurement is running (valid BPM)
	uint8_t hr_measuring = 0u;
	uint32_t hr_log_start = 0u;

	uint8_t graph_div = 0u; // Live pulse graph decimation counter
	/* Infinite loop */
	for (;;) {
		// Sleep until TIM6 signals the next 10 ms tick or the reset button was pressed
		// (the received flags are cleared automatically)
		uint32_t flags = osThreadFlagsWait(FLAG_MEASURE_TICK | FLAG_STEP_RESET,
		osFlagsWaitAny, osWaitForever);
		if (flags & osFlagsError)
			continue;

		// Reset the displayed step total if the reset button was pressed (the step log keeps its history)
		if (flags & FLAG_STEP_RESET) {
			set_step_count(&step_hnd, 0);
			prev_total_steps = 0u;
		}

		if (flags & FLAG_MEASURE_TICK) {
			calc_step(&step_hnd);
			calc_bpm(&pulse_hnd);

			// Live pulse graph: store every 4th value of the filtered signal while a finger is on
			if (get_finger_on(&pulse_hnd)) {
				if (++graph_div >= PULSE_GRAPH_DIV) {
					graph_div = 0u;
					pulse_graph_push(get_pulse_signal(&pulse_hnd));
				}
			} else if (s_pulse_graph_count != 0u) {
				pulse_graph_clear(); // finger removed: the next measurement starts with an empty graph
			}
		}

		uint32_t steps = get_step_count(&step_hnd);
		uint32_t bpm = get_bpm(&pulse_hnd);
		uint32_t now = g_tick_10ms;

		// Add the new steps to the log total (independent of the displayed total and its reset)
		if (steps > prev_total_steps) {
			log_total_steps += steps - prev_total_steps;
		}
		prev_total_steps = steps;

		// Step log every 10 min: running total
		if ((now - step_log_start) >= LOG_STEP_PERIOD_TICKS) {
			UartComm_LogStep(log_total_steps);
			step_log_start += LOG_STEP_PERIOD_TICKS; // fixed 10 min grid, no drift
		}

		// Heart rate log every 20 s while a measurement is running (bpm > 0: finger on and valid beats)
		if (bpm > 0u) {
			if (hr_measuring == 0u) {
				hr_measuring = 1u;
				hr_log_start = now; // first log 20 s after the measurement started
			} else if ((now - hr_log_start) >= LOG_HR_PERIOD_TICKS) {
				UartComm_LogHr(bpm);
				hr_log_start += LOG_HR_PERIOD_TICKS;
			}
		} else {
			hr_measuring = 0u; // finger removed: the next measurement starts a new 20 s period
		}

		// Send values to the display only if they changed (timeout 0: never block the measurement)
		if (steps != last_steps) {
			msg.type = DISP_MSG_STEPS;
			msg.value = steps;
			if (osMessageQueuePut(displayQueueHandle, &msg, 0, 0) == osOK)
				last_steps = steps; // retry next tick if full
		}

		if (bpm != last_bpm) {
			msg.type = DISP_MSG_BPM;
			msg.value = bpm;
			if (osMessageQueuePut(displayQueueHandle, &msg, 0, 0) == osOK)
				last_bpm = bpm;
		}

		if (log_total_steps != last_log_total) {
			msg.type = DISP_MSG_TOTAL_STEPS;
			msg.value = log_total_steps;
			if (osMessageQueuePut(displayQueueHandle, &msg, 0, 0) == osOK)
				last_log_total = log_total_steps;
		}
	}
  /* USER CODE END StartMeasureManagerTask */
}

/* USER CODE BEGIN Header_StartDisplayTask */
/**
 * @brief Function implementing the DisplayTask thread.
 * @param argument: Not used
 * @retval None
 */
/* USER CODE END Header_StartDisplayTask */
void StartDisplayTask(void *argument)
{
  /* USER CODE BEGIN StartDisplayTask */

	gme12864_init();
	display_graphics_init();
	e_disp_mode_t display_mode = DISP_MODE_PULSE_METER;
	uint32_t step_count = 0;  // Latest values received from the measure task
	uint8_t bpm = 0;
	uint32_t total_steps = 0; // Steps since power-on (statistics screen)
	static int16_t pulse_graph[PULSE_GRAPH_WIDTH]; // Snapshot of the live pulse graph (static: not on the task stack)
	s_disp_msg_t msg;
	/* Infinite loop */
	for (;;) {
		uint32_t timeout = DISPLAY_REFRESH_MS; // Max. sleep until the next redraw

		switch (display_mode) {
		case DISP_MODE_CLOCK: {
			RTC_TimeTypeDef time = { 0 };
			RTC_DateTypeDef date = { 0 };

			// GetDate must follow GetTime (it unlocks the RTC shadow registers)
			HAL_RTC_GetTime(&hrtc, &time, RTC_FORMAT_BIN);
			HAL_RTC_GetDate(&hrtc, &date, RTC_FORMAT_BIN);
			render_clock_frame(date.Year, date.Month, date.Date, time.Hours,
					time.Minutes, time.Seconds);

			// Wake up right after the next RTC second, so no second is skipped on the display
			// (SubSeconds counts down from SecondFraction to 0 within each second)
			timeout = ((time.SubSeconds * 1000u) / (time.SecondFraction + 1u))
					+ 1u;
			break;
		}

		case DISP_MODE_STEP_COUNTER:
			render_step_counter_frame(step_count);
			break;

		case DISP_MODE_PULSE_METER: {
			uint16_t count = pulse_graph_copy(pulse_graph);
			render_pulse_meter_frame(bpm, pulse_graph, count);
			timeout = PULSE_GRAPH_REFRESH_MS; // Live graph: redraw ~10 times per second
			break;
		}

		case DISP_MODE_STATS: {
			LogStats_t stats;

			// Statistics from the logs; redrawn every DISPLAY_REFRESH_MS, so new log records show up
			UartComm_GetStats(&stats);
			render_stats_frame(total_steps, stats.steps_last_hour,
					stats.hr_count, stats.hr_min, stats.hr_avg, stats.hr_max,
					stats.hr_last);
			break;
		}

		default:
			break;
		}

		// Sleep until a message arrives (or the refresh period elapses, e.g. for the clock),
		// then process every pending message before the next redraw
		while (osMessageQueueGet(displayQueueHandle, &msg, NULL, timeout)
				== osOK) {
			switch (msg.type) {
			case DISP_MSG_STEPS:
				step_count = msg.value;
				break;

			case DISP_MSG_BPM:
				bpm = (uint8_t) msg.value;
				break;

			case DISP_MSG_TOTAL_STEPS:
				total_steps = msg.value;
				break;

			case DISP_MSG_MODE_NEXT:
				display_mode = (display_mode + 1) % DISP_MODE_NUMBER;
				break;

			default:
				break;
			}
			timeout = 0; // Only drain the rest of the queue, do not wait again
		}
	}
  /* USER CODE END StartDisplayTask */
}

/**
  * @brief  Period elapsed callback in non blocking mode
  * @note   This function is called  when TIM2 interrupt took place, inside
  * HAL_TIM_IRQHandler(). It makes a direct call to HAL_IncTick() to increment
  * a global variable "uwTick" used as application time base.
  * @param  htim : TIM handle
  * @retval None
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  /* USER CODE BEGIN Callback 0 */
	if (htim->Instance == TIM6) {
		g_tick_10ms++;
		osThreadFlagsSet(MeasureManagerTHandle, FLAG_MEASURE_TICK);
	}
  /* USER CODE END Callback 0 */
  if (htim->Instance == TIM2)
  {
    HAL_IncTick();
  }
  /* USER CODE BEGIN Callback 1 */

  /* USER CODE END Callback 1 */
}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
	/* User can add his own implementation to report the HAL error return state */
	__disable_irq();
	while (1) {
	}
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
