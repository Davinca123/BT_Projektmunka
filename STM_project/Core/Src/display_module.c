/*
 * display_module.c
 *
 *  Created on: Nov 16, 2026
 *      Author: hallgato
 */

#include "stdio.h"
#include <display_driver.h>
#include "ugui.h"
#include "display_module.h"

// Gui instance
UG_GUI gui;


/************************************************************************
 ********************** Port Functions **********************************
 ***********************************************************************/
// uGUI pixel callback function
void pixel_draw_handler(UG_S16 x, UG_S16 y, UG_COLOR color) {
    // Cast uGUI coordinates and color to match your driver's expected types
    gme12864_draw_pixel((uint8_t)x, (uint8_t)y, (uint8_t)color);
}

/************************************************************************
 ********************** Private Functions *******************************
 ***********************************************************************/



/************************************************************************
 ********************** Global Functions ********************************
 ***********************************************************************/

void display_graphics_init(void) {
    // Initialize uGUI
    UG_Init(&gui, pixel_draw_handler, GME12864_WIDTH, GME12864_HEIGHT);

    UG_FontSelect(&FONT_8X12);
}

void render_clock_frame(uint8_t year, uint8_t month, uint8_t day,
                        uint8_t hours, uint8_t minutes, uint8_t seconds)
{
  gme12864_clear();

  UG_DrawFrame(0, 0, 127, 63, 1);

  char buf[32];

  snprintf(buf, sizeof(buf), "%02u:%02u:%02u", (unsigned int)hours,
           (unsigned int)minutes, (unsigned int)seconds);
  UG_PutString(32, 18, buf);


  snprintf(buf, sizeof(buf), "20%02u-%02u-%02u", (unsigned int)year,
           (unsigned int)month, (unsigned int)day);
  UG_PutString(24, 34, buf);

  gme12864_update();
}

void render_step_counter_frame(uint32_t step_count)
{
  gme12864_clear();

  UG_DrawFrame(0, 0, 127, 63, 1);

  char buf[32];
  snprintf(buf, sizeof(buf), "Step: %u", (unsigned int)step_count);
  UG_PutString(4, 25, buf);

  gme12864_update();
}

// Live graph area below the "Pulse: xx" text, inside the frame
#define GRAPH_LEFT        1
#define GRAPH_TOP         17
#define GRAPH_BOTTOM      61
#define GRAPH_MIN_RANGE   100  // Min. vertical scale, so noise without beats is not zoomed to full height

// samples: filtered pulse signal from the oldest to the newest (max. PULSE_GRAPH_WIDTH), count < 2: no finger
void render_pulse_meter_frame(uint8_t bpm, const int16_t *samples, uint16_t count)
{
  gme12864_clear();

  UG_DrawFrame(0, 0, 127, 63, 1);

  char buf[32];
  if (bpm > 0u)
  {
    snprintf(buf, sizeof(buf), "Pulse: %u", (unsigned int)bpm);
  }
  else
  {
    snprintf(buf, sizeof(buf), "Pulse: --"); // No valid BPM yet
  }
  UG_PutString(4, 3, buf);

  if ((samples == NULL) || (count < 2u))
  {
    UG_PutString(16, 34, "Place finger");
  }
  else
  {
    if (count > PULSE_GRAPH_WIDTH)
    {
      count = PULSE_GRAPH_WIDTH;
    }

    // Auto scale to the visible samples
    int32_t min = samples[0];
    int32_t max = samples[0];
    for (uint16_t i = 1u; i < count; i++)
    {
      if (samples[i] < min) min = samples[i];
      if (samples[i] > max) max = samples[i];
    }
    int32_t range = max - min;
    if (range < GRAPH_MIN_RANGE)
    {
      min = ((min + max) / 2) - (GRAPH_MIN_RANGE / 2);
      range = GRAPH_MIN_RANGE;
    }

    // Newest sample at the right edge, the graph scrolls to the left
    int32_t x0 = GRAPH_LEFT + (int32_t)(PULSE_GRAPH_WIDTH - count);
    int32_t prev_x = x0;
    int32_t prev_y = GRAPH_BOTTOM - (((samples[0] - min) * (GRAPH_BOTTOM - GRAPH_TOP)) / range);
    for (uint16_t i = 1u; i < count; i++)
    {
      int32_t x = x0 + i;
      int32_t y = GRAPH_BOTTOM - (((samples[i] - min) * (GRAPH_BOTTOM - GRAPH_TOP)) / range);
      UG_DrawLine((UG_S16)prev_x, (UG_S16)prev_y, (UG_S16)x, (UG_S16)y, 1);
      prev_x = x;
      prev_y = y;
    }
  }

  gme12864_update();
}

void render_stats_frame(uint32_t total_steps, uint32_t steps_last_hour,
                        uint16_t hr_count, uint8_t hr_min, uint8_t hr_avg,
                        uint8_t hr_max, uint8_t hr_last)
{
  gme12864_clear();

  // Smaller font: title + 4 lines fit on the screen (6x10 px -> max. 20 chars per line inside the frame)
  UG_FontSelect(&FONT_6X10);

  UG_DrawFrame(0, 0, 127, 63, 1);
  UG_PutString(34, 2, "Statistics");
  UG_DrawLine(0, 13, 127, 13, 1);

  char buf[32];
  snprintf(buf, sizeof(buf), "Steps total: %lu", (unsigned long)total_steps);
  UG_PutString(4, 16, buf);

  snprintf(buf, sizeof(buf), "Steps 1h:    %lu", (unsigned long)steps_last_hour);
  UG_PutString(4, 27, buf);

  if (hr_count > 0u)
  {
    snprintf(buf, sizeof(buf), "HR min/max: %u/%u", (unsigned int)hr_min, (unsigned int)hr_max);
    UG_PutString(4, 38, buf);

    snprintf(buf, sizeof(buf), "HR avg/last: %u/%u", (unsigned int)hr_avg, (unsigned int)hr_last);
    UG_PutString(4, 49, buf);
  }
  else
  {
    UG_PutString(4, 38, "HR: no data");
  }

  // Restore the default font of the other screens
  UG_FontSelect(&FONT_8X12);

  gme12864_update();
}

void render_sample_screen(void) {
    // 1. Clear the local framebuffer
    gme12864_clear();

    // 2. Draw a geometric border around the screen (x0, y0, x1, y1, color)
    UG_DrawFrame(0, 0, 127, 63, 1);

    // 3. Draw a dividing line
    UG_DrawLine(0, 15, 127, 15, 1);

    // 4. Write text and numbers
    UG_FontSelect(&FONT_8X12);
    UG_PutString(4, 3, "GME12864 OLED");

    // To print numbers or formatted variables, use standard sprintf then UG_PutString:
    char buf[32];
    int sensor_value = 42;
    sprintf(buf, "Sensor: %d", sensor_value);
    UG_PutString(4, 25, buf);

    // 5. Flush the updated framebuffer over I2C to the physical OLED
    gme12864_update();
}
