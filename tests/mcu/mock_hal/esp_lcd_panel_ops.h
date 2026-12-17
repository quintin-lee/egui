#ifndef MOCK_ESP_LCD_PANEL_OPS_H
#define MOCK_ESP_LCD_PANEL_OPS_H

typedef void *esp_lcd_panel_handle_t;
typedef int esp_err_t;

#define ESP_OK   0
#define ESP_FAIL (-1)

esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x_start, int y_start,
                                    int x_end, int y_end, const void *color_data);

#endif
