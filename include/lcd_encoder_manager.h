#ifndef LCD_ENCODER_MANAGER_H
#define LCD_ENCODER_MANAGER_H

#include <Arduino.h>
#include <LiquidCrystal.h>
#include <iic_manager.h>
#include <session_manager.h>
#include <thingsboard_manager.h>
#include <wifi_manager.h>

#define LCD_RS 32
#define LCD_EN 13
#define LCD_D4 33
#define LCD_D5 25
#define LCD_D6 26
#define LCD_D7 27
#define LCD_COLS 20
#define LCD_ROWS 4

#define ENC_CLK 19
#define ENC_DT 18
#define ENC_SW 17

#define DEBOUNCE_MS 50
#define HOLD_MS 1000

#define ENC_DEBOUNCE_US 1000
#define VISIBLE_ROWS 3
#define FEEDBACK_MS 600

#define LEVEL_TOP 0
#define LEVEL_DRAWERS 1
#define LEVEL_CONTAINERS 2
#define LEVEL_COMMANDS 3
#define LEVEL_PSA_LIST 4
#define LEVEL_PSA_COMMANDS 5
#define LEVEL_ASSOCIATE 6
#define LEVEL_PICK 7
#define LEVEL_PLACE 8

// Drawer commands
#define CMD_IDX_GREEN 0
#define CMD_IDX_RED 1
#define CMD_IDX_ADD_PSA 2
#define CMD_IDX_REM_PSA 3
#define CMD_IDX_BACK 4

// PSA commands
#define PSA_CMD_IDX_GREEN 0
#define PSA_CMD_IDX_RED 1
#define PSA_CMD_IDX_REMOVE 2
#define PSA_CMD_IDX_BACK 3

// Custom characters
#define CHAR_ARROW 0
#define CHAR_ARROW_UP 1
#define CHAR_ARROW_DOWN 2

void lcd_encoder_init();
void encoder_update();
void encoder_requestRedraw();

#endif