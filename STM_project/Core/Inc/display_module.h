/*
 * display_module.h
 *
 *  Created on: Nov 16, 2026
 *      Author: hallgato
 */

#ifndef INC_DISPLAY_MODULE_H_
#define INC_DISPLAY_MODULE_H_

#include "ugui.h"

/* Live pulse graph: one sample per pixel column inside the frame */
#define PULSE_GRAPH_WIDTH  126u

/* Number of display modes (clock, step counter, pulse meter, statistics) */
#define DISP_MODE_NUMBER  4u

typedef enum {
  DISP_MODE_CLOCK         = 0,
  DISP_MODE_STEP_COUNTER  = 1,
  DISP_MODE_PULSE_METER   = 2,
  DISP_MODE_STATS         = 3
} e_disp_mode_t;

/* Message types sent to the display task via its queue */
typedef enum {
  DISP_MSG_STEPS       = 0,  // value: step count
  DISP_MSG_BPM         = 1,  // value: pulse in BPM
  DISP_MSG_MODE_NEXT   = 2,  // value: unused (switch to next display mode)
  DISP_MSG_TOTAL_STEPS = 3   // value: steps since power-on (log total, not affected by the reset button)
} e_disp_msg_type_t;

typedef struct {
  e_disp_msg_type_t type;
  uint32_t value;
} s_disp_msg_t;

extern void pixel_draw_handler(UG_S16 x, UG_S16 y, UG_COLOR color);
extern void display_graphics_init(void);
extern void render_clock_frame(uint8_t year, uint8_t month, uint8_t day,
                               uint8_t hours, uint8_t minutes, uint8_t seconds);
extern void render_step_counter_frame(uint32_t step_count);
extern void render_pulse_meter_frame(uint8_t bpm, const int16_t *samples, uint16_t count);
extern void render_stats_frame(uint32_t total_steps, uint32_t steps_last_hour,
                               uint16_t hr_count, uint8_t hr_min, uint8_t hr_avg,
                               uint8_t hr_max, uint8_t hr_last);
extern void render_sample_screen(void);

#endif /* INC_DISPLAY_MODULE_H_ */
