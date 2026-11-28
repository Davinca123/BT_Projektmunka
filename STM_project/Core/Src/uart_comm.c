/*
 * uart_comm.c
 *
 *  Created on: Nov 23, 2026
 *      Author: leven
 */

#include "uart_comm.h"
#include <stdio.h>

static uint8_t s_rx_buff[32u] = { 0u };
static uint8_t s_tx_buff[128u] = { 0u };
static uint8_t s_rx_index = 0u;

static LogRecord_t s_step_logs[MAX_STEP_LOGS];
static uint16_t s_step_log_count = 0u;
static uint16_t s_step_log_head = 0u; // Ring buffer write pointer: index of the next record

static LogRecord_t s_hr_logs[MAX_HR_LOGS];
static uint16_t s_hr_log_count = 0u;
static uint16_t s_hr_log_head = 0u;   // Ring buffer write pointer: index of the next record

uint8_t g_uart_rx_char[1u] = { 0u };
volatile uint8_t gb_flags = 0u;

void UartComm_RxCharReceived(uint8_t ch) {
	if ((ch == (uint8_t) '\n') && (s_rx_index > 0u)) {
		s_rx_buff[s_rx_index] = ch;
		s_rx_index = 0u;
		switch (s_rx_buff[1u]) {
		case '1':
			gb_flags |= REQ_ALL_FLAG_MASK;
			break;
		case '2':
			gb_flags |= TIME_FLAG_MASK;
			break;
		default:
			break;
		}
	} else if ((ch != (uint8_t) '#') && (s_rx_index == 0u)) {
		return;
	} else if (s_rx_index < (sizeof(s_rx_buff) - 1u)) {
		s_rx_buff[s_rx_index++] = ch;
	} else {
		s_rx_index = 0u;
	}
}

static void handle_time_set(void) {
	RTC_TimeTypeDef time_now = { 0 };
	RTC_DateTypeDef date_now = { 0 };
	uint32_t y, m, d, hr, min, sec;

	if (sscanf((char*) s_rx_buff, "#2 %u-%u-%u %u:%u:%u", &y, &m, &d, &hr, &min,
			&sec) == 6) {
		date_now.Year = (uint8_t) y;
		date_now.Month = (uint8_t) m;
		date_now.Date = (uint8_t) d;
		time_now.Hours = (uint8_t) hr;
		time_now.Minutes = (uint8_t) min;
		time_now.Seconds = (uint8_t) sec;

		HAL_RTC_SetDate(&hrtc, &date_now, RTC_FORMAT_BIN);
		HAL_RTC_SetTime(&hrtc, &time_now, RTC_FORMAT_BIN);
	}
}

static void handle_req_all(void) {
	int len = 0;

	for (uint16_t i = 0u; i < s_hr_log_count; i++) {
		// Oldest record first: when the buffer is full, it is at the write pointer
		uint16_t idx = (uint16_t) ((((s_hr_log_count < MAX_HR_LOGS) ? 0u : s_hr_log_head) + i) % MAX_HR_LOGS);
		len = snprintf((char*) s_tx_buff, sizeof(s_tx_buff),
				"%lu-%02u:%02u:%02u%s", s_hr_logs[idx].value, s_hr_logs[idx].hours,
				s_hr_logs[idx].minutes, s_hr_logs[idx].seconds,
				(i < (s_hr_log_count - 1u)) ? "," : ";");
		HAL_UART_Transmit(&huart2, s_tx_buff, (uint16_t) len, HAL_MAX_DELAY);
	}
	if (s_hr_log_count == 0u) {
		HAL_UART_Transmit(&huart2, (uint8_t*) ";", 1u, HAL_MAX_DELAY);
	}

	for (uint16_t i = 0u; i < s_step_log_count; i++) {
		// Oldest record first: when the buffer is full, it is at the write pointer
		uint16_t idx = (uint16_t) ((((s_step_log_count < MAX_STEP_LOGS) ? 0u : s_step_log_head) + i) % MAX_STEP_LOGS);
		len = snprintf((char*) s_tx_buff, sizeof(s_tx_buff),
				"%lu-%02u:%02u:%02u%s", s_step_logs[idx].value,
				s_step_logs[idx].hours, s_step_logs[idx].minutes,
				s_step_logs[idx].seconds,
				(i < (s_step_log_count - 1u)) ? "," : ";");
		HAL_UART_Transmit(&huart2, s_tx_buff, (uint16_t) len, HAL_MAX_DELAY);
	}
	if (s_step_log_count == 0u) {
		HAL_UART_Transmit(&huart2, (uint8_t*) ";", 1u, HAL_MAX_DELAY);
	}

	HAL_UART_Transmit(&huart2, (uint8_t*) "\r\n", 2u, HAL_MAX_DELAY);
}

static void handle_button_step(void) {
	RTC_TimeTypeDef time_now = { 0 };
	RTC_DateTypeDef date_now = { 0 };
	uint32_t next_val =
			(s_step_log_count > 0u) ?
					(s_step_logs[s_step_log_count - 1u].value + 1u) : 1u;

	if (s_step_log_count < MAX_STEP_LOGS) {
		HAL_RTC_GetTime(&hrtc, &time_now, RTC_FORMAT_BIN);
		HAL_RTC_GetDate(&hrtc, &date_now, RTC_FORMAT_BIN);

		LogRecord_t log = { next_val, date_now.Year, date_now.Month,
				date_now.Date, time_now.Hours, time_now.Minutes,
				time_now.Seconds };
		s_step_logs[s_step_log_count++] = log;
	}
}

void UartComm_Process(void) {
	if (gb_flags & TIME_FLAG_MASK) {
		handle_time_set();
		gb_flags &= ~TIME_FLAG_MASK;
	}
	if (gb_flags & REQ_ALL_FLAG_MASK) {
		handle_req_all();
		gb_flags &= ~REQ_ALL_FLAG_MASK;
	}
}

static void record_log(LogRecord_t *buf, uint16_t *count, uint16_t *head,
		uint16_t max_len, uint32_t val) {
	RTC_TimeTypeDef time_now = { 0 };
	RTC_DateTypeDef date_now = { 0 };

	if ((buf == NULL) || (count == NULL) || (head == NULL)) {
		return;
	}

	HAL_RTC_GetTime(&hrtc, &time_now, RTC_FORMAT_BIN);
	HAL_RTC_GetDate(&hrtc, &date_now, RTC_FORMAT_BIN);

	buf[*head].value = val;
	buf[*head].year = date_now.Year;
	buf[*head].month = date_now.Month;
	buf[*head].day = date_now.Date;
	buf[*head].hours = time_now.Hours;
	buf[*head].minutes = time_now.Minutes;
	buf[*head].seconds = time_now.Seconds;
	*head = (uint16_t) ((*head + 1u) % max_len); // Wrap around: when full, the oldest record gets overwritten
	if (*count < max_len) {
		(*count)++;
	}
}

void UartComm_LogStep(uint32_t step_count) {
	record_log(s_step_logs, &s_step_log_count, &s_step_log_head, MAX_STEP_LOGS, step_count);
}

void UartComm_LogHr(uint32_t bpm) {
	record_log(s_hr_logs, &s_hr_log_count, &s_hr_log_head, MAX_HR_LOGS, bpm);
}

void UartComm_ResetStepLogs(void) {
	s_step_log_count = 0u;
	s_step_log_head = 0u;
}

#define STEP_LOGS_PER_HOUR   6u // One step record every 10 min

void UartComm_GetStats(LogStats_t *stats) {
	if (stats == NULL) {
		return;
	}

	// Steps in the last hour: newest running total minus the total one hour (6 records) earlier.
	// The totals start at 0 at power-on, so with fewer records the newest total is the value itself.
	stats->steps_last_hour = 0u;
	if (s_step_log_count > 0u) {
		uint16_t newest = (uint16_t) ((s_step_log_head + MAX_STEP_LOGS - 1u) % MAX_STEP_LOGS);
		uint32_t hour_ago = 0u;
		if (s_step_log_count > STEP_LOGS_PER_HOUR) {
			hour_ago = s_step_logs[(newest + MAX_STEP_LOGS - STEP_LOGS_PER_HOUR) % MAX_STEP_LOGS].value;
		}
		stats->steps_last_hour = s_step_logs[newest].value - hour_ago;
	}

	// Heart rate: min / max / average of all records, and the newest record
	stats->hr_count = s_hr_log_count;
	stats->hr_min = 0u;
	stats->hr_max = 0u;
	stats->hr_avg = 0u;
	stats->hr_last = 0u;
	if (s_hr_log_count > 0u) {
		uint32_t sum = 0u;
		uint32_t min = UINT32_MAX;
		uint32_t max = 0u;
		for (uint16_t i = 0u; i < s_hr_log_count; i++) {
			uint32_t bpm = s_hr_logs[i].value;
			sum += bpm;
			if (bpm < min) {
				min = bpm;
			}
			if (bpm > max) {
				max = bpm;
			}
		}
		stats->hr_min = (uint8_t) min;
		stats->hr_max = (uint8_t) max;
		stats->hr_avg = (uint8_t) ((sum + (s_hr_log_count / 2u)) / s_hr_log_count); // rounded
		stats->hr_last = (uint8_t) s_hr_logs[(s_hr_log_head + MAX_HR_LOGS - 1u) % MAX_HR_LOGS].value;
	}
}
