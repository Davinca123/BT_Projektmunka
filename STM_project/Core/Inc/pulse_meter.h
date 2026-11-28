/*
 * pulse_meter.h
 *
 *  Created on: Nov 23, 2026
 *      Author: hallgato
 */

#ifndef INC_PULSE_METER_H_
#define INC_PULSE_METER_H_




typedef struct {
  float ir_avg;             // DC component of heart rate measurement
  float ir_ac_filtered;     // AC component of heart rate measurement

  uint8_t ready_for_beat;
  uint8_t beat_cooldown;    // Idle time between heartbeats
  uint32_t last_beat_time;  // Last heartbeat time (in samples)
  uint32_t sample_count;    // Own time base: number of processed samples (100 Hz -> 10 ms each)
  uint8_t bpm;              // Pulse in BPM
  uint8_t is_finger_on;     // Finger detected in the newest sample
}s_pulse_meter_handle_t;

extern void init_pulse_meter(s_pulse_meter_handle_t* hnd);
extern uint8_t get_bpm(s_pulse_meter_handle_t* hnd);
extern uint8_t get_finger_on(s_pulse_meter_handle_t* hnd);
extern float get_pulse_signal(s_pulse_meter_handle_t* hnd);
extern void calc_bpm(s_pulse_meter_handle_t* hnd);

#endif /* INC_PULSE_METER_H_ */
