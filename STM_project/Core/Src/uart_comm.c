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
static uint16_t s_hr_log_head = 0u; // Ring buffer write pointer: index of the next record

uint8_t g_uart_rx_char[1u] = { 0u };
volatile uint8_t gb_flags = 0u;

void UartComm_LoadDummyData(void) {
	static const LogRecord_t demo_hr[] = { { .value = 68u, .year = 26u, .month =
			11u, .day = 28u, .hours = 19u, .minutes = 15u, .seconds = 10u }, {
			.value = 79u, .year = 26u, .month = 11u, .day = 28u, .hours = 20u,
			.minutes = 5u, .seconds = 40u },
			{ .value = 66u, .year = 26u, .month = 11u, .day = 29u, .hours = 9u,
					.minutes = 30u, .seconds = 0u }, { .value = 84u,
					.year = 26u, .month = 11u, .day = 29u, .hours = 14u,
					.minutes = 20u, .seconds = 15u }, };

	static const LogRecord_t demo_steps[] = { { .value = 120u, .year = 26u,
			.month = 11u, .day = 28u, .hours = 18u, .minutes = 10u, .seconds =
					0u }, { .value = 470u, .year = 26u, .month = 11u,
			.day = 28u, .hours = 19u, .minutes = 25u, .seconds = 0u }, {
			.value = 820u, .year = 26u, .month = 11u, .day = 29u, .hours = 10u,
			.minutes = 45u, .seconds = 0u }, { .value = 1350u, .year = 26u,
			.month = 11u, .day = 29u, .hours = 11u, .minutes = 50u, .seconds =
					0u }, };

	s_hr_log_count = 0u;
	s_hr_log_head = 0u;
	uint16_t hr_n = (uint16_t) (sizeof(demo_hr) / sizeof(demo_hr[0]));
	if (hr_n > MAX_HR_LOGS) {
		hr_n = MAX_HR_LOGS;
	}
	for (uint16_t i = 0u; i < hr_n; i++) {
		s_hr_logs[s_hr_log_head] = demo_hr[i];
		s_hr_log_head = (uint16_t) ((s_hr_log_head + 1u) % MAX_HR_LOGS);
		s_hr_log_count++;
	}

	s_step_log_count = 0u;
	s_step_log_head = 0u;
	uint16_t step_n = (uint16_t) (sizeof(demo_steps) / sizeof(demo_steps[0]));
	if (step_n > MAX_STEP_LOGS) {
		step_n = MAX_STEP_LOGS;
	}
	for (uint16_t i = 0u; i < step_n; i++) {
		s_step_logs[s_step_log_head] = demo_steps[i];
		s_step_log_head = (uint16_t) ((s_step_log_head + 1u) % MAX_STEP_LOGS);
		s_step_log_count++;
	}
}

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

static uint8_t parse_2digits(const uint8_t *p) {
	return (uint8_t) (((p[0] - '0') * 10u) + (p[1] - '0'));
}

static void handle_time_set(void) {
	RTC_DateTypeDef sDate = { 0 };
	RTC_TimeTypeDef sTime = { 0 };

	sDate.Year = parse_2digits(&s_rx_buff[3]);
	sDate.Month = parse_2digits(&s_rx_buff[6]);
	sDate.Date = parse_2digits(&s_rx_buff[9]);
	sTime.Hours = parse_2digits(&s_rx_buff[12]);
	sTime.Minutes = parse_2digits(&s_rx_buff[15]);
	sTime.Seconds = parse_2digits(&s_rx_buff[18]);

	HAL_RTC_SetDate(&hrtc, &sDate, RTC_FORMAT_BIN);
	HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
}

static void handle_req_all(void) {
	int len = 0;

	for (uint16_t i = 0u; i < s_hr_log_count; i++) {
		// Oldest record first: when the buffer is full, it is at the write pointer
		uint16_t idx = (uint16_t) (((
				(s_hr_log_count < MAX_HR_LOGS) ? 0u : s_hr_log_head) + i)
				% MAX_HR_LOGS);
		len = snprintf((char*) s_tx_buff, sizeof(s_tx_buff),
				"%lu %02u-%02u-%02u %02u:%02u:%02u%s", s_hr_logs[idx].value,
				s_hr_logs[idx].year, s_hr_logs[idx].month, s_hr_logs[idx].day,
				s_hr_logs[idx].hours, s_hr_logs[idx].minutes,
				s_hr_logs[idx].seconds,
				(i < (s_hr_log_count - 1u)) ? "," : ";");
		HAL_UART_Transmit(&huart2, s_tx_buff, (uint16_t) len, HAL_MAX_DELAY);
	}
	if (s_hr_log_count == 0u) {
		HAL_UART_Transmit(&huart2, (uint8_t*) ";", 1u, HAL_MAX_DELAY);
	}

	for (uint16_t i = 0u; i < s_step_log_count; i++) {
		// Oldest record first: when the buffer is full, it is at the write pointer
		uint16_t idx = (uint16_t) (((
				(s_step_log_count < MAX_STEP_LOGS) ? 0u : s_step_log_head) + i)
				% MAX_STEP_LOGS);
		len = snprintf((char*) s_tx_buff, sizeof(s_tx_buff),
				"%lu %02u-%02u-%02u %02u:%02u:%02u%s", s_step_logs[idx].value,
				s_step_logs[idx].year, s_step_logs[idx].month,
				s_step_logs[idx].day, s_step_logs[idx].hours,
				s_step_logs[idx].minutes, s_step_logs[idx].seconds,
				(i < (s_step_log_count - 1u)) ? "," : ";");
		HAL_UART_Transmit(&huart2, s_tx_buff, (uint16_t) len, HAL_MAX_DELAY);
	}
	if (s_step_log_count == 0u) {
		HAL_UART_Transmit(&huart2, (uint8_t*) ";", 1u, HAL_MAX_DELAY);
	}

	HAL_UART_Transmit(&huart2, (uint8_t*) "\r\n", 2u, HAL_MAX_DELAY);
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
	record_log(s_step_logs, &s_step_log_count, &s_step_log_head, MAX_STEP_LOGS,
			step_count);
}

void UartComm_LogHr(uint32_t bpm) {
	record_log(s_hr_logs, &s_hr_log_count, &s_hr_log_head, MAX_HR_LOGS, bpm);
}

void UartComm_GetStats(LogStats_t *stats) {
	if (stats == NULL) {
		return;
	}

// Steps in the last hour: newest running total minus the total one hour (6 records) earlier.
// The totals start at 0 at power-on, so with fewer records the newest total is the value itself.
	stats->steps_last_hour = 0u;
	if (s_step_log_count > 0u) {
		uint16_t newest = (uint16_t) ((s_step_log_head + MAX_STEP_LOGS - 1u)
				% MAX_STEP_LOGS);
		uint32_t hour_ago = 0u;
		if (s_step_log_count > STEP_LOGS_PER_HOUR) {
			hour_ago = s_step_logs[(newest + MAX_STEP_LOGS - STEP_LOGS_PER_HOUR)
					% MAX_STEP_LOGS].value;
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
		stats->hr_avg = (uint8_t) ((sum + (s_hr_log_count / 2u))
				/ s_hr_log_count); // rounded
		stats->hr_last = (uint8_t) s_hr_logs[(s_hr_log_head + MAX_HR_LOGS - 1u)
				% MAX_HR_LOGS].value;
	}
}
