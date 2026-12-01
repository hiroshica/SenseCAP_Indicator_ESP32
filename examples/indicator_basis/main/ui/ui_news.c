// 気象ニュースの画面。SquareLine Studioでは作っていない

#include "ui.h"
#include "ui_helpers.h"
#include "news_parse.h"
#include "esp_heap_caps.h"
#include <string.h>

#define NEWS_HEADER_HEIGHT      (96)
#define NEWS_PANEL_HEIGHT       (340)
#define NEWS_PAD                (16)
#define NEWS_LINE_WIDTH         (480 - NEWS_PAD * 2)

#define NEWS_SCROLL_PERIOD_MS   (60)    // この間隔で1pxずつ進む(1行に約2秒)
#define NEWS_TOUCH_WAIT_MS      (5000)  // 触り終えてから自動スクロールに戻るまで
#define NEWS_EDGE_WAIT_MS       (4000)  // 一番上と一番下で止まる時間

lv_obj_t *ui_screen_news;
lv_obj_t *ui_news_time;
lv_obj_t *ui_news_date;
lv_obj_t *ui_infobar4;
lv_obj_t *ui_wbgt_infobar4;

static lv_obj_t *ui_news_panel;
static lv_obj_t *ui_news_updated;
static lv_obj_t *ui_news_list;

static uint32_t wait_start; // この時刻からwait_msの間は自動スクロールしない
static uint32_t wait_ms;
static bool at_end;         // 一番下で止まっている

static void __wait_set(uint32_t ms)
{
      wait_start = lv_tick_get();
      wait_ms = ms;
}

/* ---------------------------------------------------------- */
//  行の折り返し
/* ---------------------------------------------------------- */

// LVGLの折り返しは、かなや句読点の続くところで行が短くなる。そのため、ここで改行を入れておく

// UTF-8の1文字を読み、次の文字の位置を返す
static const char *__char_next(const char *p, uint32_t *p_code)
{
      uint32_t i = 0;
      *p_code = _lv_txt_encoded_next(p, &i);
      return p + (i > 0 ? i : 1);
}

static bool __char_in(const char *p_chars, uint32_t code)
{
      while (*p_chars)
      {
            uint32_t c;
            p_chars = __char_next(p_chars, &c);
            if (c == code)
            {
                  return true;
            }
      }
      return false;
}

// 行の先頭に来てはいけない文字
static bool __no_line_start(uint32_t code)
{
      return __char_in("、。，．・：；！？）〕］｝〉》」』】ー々ぁぃぅぇぉっゃゅょァィゥェォッャュョ", code);
}

// 行の最後に来てはいけない文字
static bool __no_line_end(uint32_t code)
{
      return __char_in("（〔［｛〈《「『【", code);
}

// 改行を入れた文字列をp_outに書き、終端を含めた長さを返す。p_outにはlen * 2 + 1バイト必要
static size_t __text_wrap(char *p_out, const char *p_text, size_t len, const lv_font_t *p_font)
{
      const char *p_end = p_text + len;
      const char *p = p_text;
      const char *p_line = p_text;      // 行の先頭
      const char *p_break = p_text;     // この行で最後に見つけた、改行できる位置
      lv_coord_t width = 0;
      lv_coord_t break_width = 0;       // 行の先頭からp_breakまでの幅
      uint32_t prev = 0;
      size_t out = 0;

      while (p < p_end)
      {
            uint32_t code;
            const char *p_next = __char_next(p, &code);
            if (p_next > p_end)
            {
                  break;
            }
            if (p > p_line && !__no_line_start(code) && !__no_line_end(prev))
            {
                  p_break = p;
                  break_width = width;
            }

            lv_coord_t char_width = lv_font_get_glyph_width(p_font, code, 0);
            if (width + char_width > NEWS_LINE_WIDTH && p > p_line)
            {
                  if (p_break == p_line)
                  {
                        // 改行できる位置がないときは、ここで改行する
                        p_break = p;
                        break_width = width;
                  }
                  memcpy(p_out + out, p_line, p_break - p_line);
                  out += p_break - p_line;
                  p_out[out++] = '\n';
                  width -= break_width;
                  p_line = p_break;
                  break_width = 0;
            }
            width += char_width;
            prev = code;
            p = p_next;
      }
      memcpy(p_out + out, p_line, p - p_line);
      out += p - p_line;
      p_out[out++] = '\0';
      return out;
}

/* ---------------------------------------------------------- */
//  表示する文章
/* ---------------------------------------------------------- */

// p_outに書いた文字列をそのままラベルで使う。使った長さを返す
static size_t __para_add(char *p_out, const char *p_text, size_t len)
{
      lv_color_t color = lv_color_hex(0xFFFFFF);
      lv_coord_t pad_top = 0;

      switch (p_text[0])
      {
      case NEWS_MARK_HEADING:
            color = lv_color_hex(0x7FD481);
            pad_top = 12;
            break;
      case NEWS_MARK_WARNING:
            color = lv_color_hex(0xFFB000);
            break;
      case NEWS_MARK_NOTE:
            color = lv_color_hex(0xA0A8B0);
            break;
      default:
            break;
      }
      if ((unsigned char)p_text[0] < 0x20)
      {
            p_text++;
            len--;
      }

      size_t out = __text_wrap(p_out, p_text, len, &ui_font_jp24);
      // 1つの長いラベルにすると描画が遅いので、段落ごとに分ける
      lv_obj_t *label = lv_label_create(ui_news_list);
      lv_label_set_text_static(label, p_out);
      lv_obj_set_style_text_color(label, color, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_pad_top(label, pad_top, LV_PART_MAIN | LV_STATE_DEFAULT);
      return out;
}

void ui_news_set(const char *p_text, const char *p_updated)
{
      // 内蔵RAMを減らさないように、文字列はPSRAMに置く
      static char *p_last = NULL; // 前回の文章
      static char *p_wrapped = NULL; // ラベルが使っている文字列

      // 同じ内容なら、読んでいる途中の画面を作り直さない
      if (p_last != NULL && strcmp(p_last, p_text) == 0)
      {
            lv_label_set_text(ui_news_updated, p_updated);
            return;
      }

      size_t size = strlen(p_text) + 1;
      char *p_new_last = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
      char *p_new_wrapped = heap_caps_malloc(size * 2, MALLOC_CAP_SPIRAM);
      if (p_new_last == NULL || p_new_wrapped == NULL)
      {
            heap_caps_free(p_new_last);
            heap_caps_free(p_new_wrapped);
            return;
      }

      lv_coord_t y = lv_obj_get_scroll_y(ui_news_panel);
      lv_obj_clean(ui_news_list);
      heap_caps_free(p_last);
      heap_caps_free(p_wrapped);
      p_last = p_new_last;
      p_wrapped = p_new_wrapped;
      memcpy(p_last, p_text, size);
      lv_label_set_text(ui_news_updated, p_updated);

      char *p_out = p_wrapped;
      while (*p_text)
      {
            size_t len = strcspn(p_text, "\n");
            if (len > 0)
            {
                  p_out += __para_add(p_out, p_text, len);
            }
            p_text += len;
            if (*p_text)
            {
                  p_text++;
            }
      }

      // 短くなったときは、新しい一番下までにする
      lv_obj_update_layout(ui_news_panel);
      lv_coord_t y_max = lv_obj_get_scroll_y(ui_news_panel) + lv_obj_get_scroll_bottom(ui_news_panel);
      lv_obj_scroll_to_y(ui_news_panel, LV_CLAMP(0, y, LV_MAX(y_max, 0)), LV_ANIM_OFF);
      at_end = false;
}

/* ---------------------------------------------------------- */
//  スクロールと画面の切り替え
/* ---------------------------------------------------------- */

static void __scroll_timer_cb(lv_timer_t *timer)
{
      if (lv_scr_act() != ui_screen_news)
      {
            return;
      }
      // 指で動かしている間と、離したあとに流れている間
      if (lv_obj_is_scrolling(ui_news_panel))
      {
            at_end = false;
            __wait_set(NEWS_TOUCH_WAIT_MS);
            return;
      }
      if (lv_tick_elaps(wait_start) < wait_ms)
      {
            return;
      }

      if (lv_obj_get_scroll_bottom(ui_news_panel) > 0)
      {
            at_end = false;
            lv_obj_scroll_by(ui_news_panel, 0, -1, LV_ANIM_OFF);
      }
      else if (lv_obj_get_scroll_y(ui_news_panel) > 0)
      {
            if (at_end)
            {
                  lv_obj_scroll_to_y(ui_news_panel, 0, LV_ANIM_OFF);
            }
            at_end = !at_end;
            __wait_set(NEWS_EDGE_WAIT_MS);
      }
}

static void __panel_event_cb(lv_event_t *e)
{
      lv_event_code_t event_code = lv_event_get_code(e);
      if (event_code == LV_EVENT_PRESSED || event_code == LV_EVENT_PRESSING || event_code == LV_EVENT_RELEASED)
      {
            at_end = false;
            __wait_set(NEWS_TOUCH_WAIT_MS);
      }
}

static void ui_event_screen_news(lv_event_t *e)
{
      lv_event_code_t event_code = lv_event_get_code(e);
      if (event_code == LV_EVENT_SCREEN_LOAD_START)
      {
            at_end = false;
            lv_obj_scroll_to_y(ui_news_panel, 0, LV_ANIM_OFF);
            __wait_set(NEWS_EDGE_WAIT_MS);
      }
      // 上下の動きはニュースのスクロールに使う
      if (event_code == LV_EVENT_GESTURE)
      {
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
            if (dir == LV_DIR_RIGHT)
            {
                  _ui_screen_change(ui_screen_sensor, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0);
            }
            else if (dir == LV_DIR_LEFT)
            {
                  _ui_screen_change(ui_screen_setting, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0);
            }
      }
}

void ui_screen_news_screen_init(void)
{
      ui_screen_news = lv_obj_create(NULL);
      lv_obj_clear_flag(ui_screen_news, LV_OBJ_FLAG_SCROLLABLE); /// Flags
      lv_obj_set_style_text_font(ui_screen_news, &ui_font_jp24, LV_PART_MAIN | LV_STATE_DEFAULT);

      // 上の部分は固定で、スクロールしない
      ui_news_time = lv_label_create(ui_screen_news);
      lv_obj_set_pos(ui_news_time, 20, 22);
      lv_label_set_text(ui_news_time, "--:--");
      lv_obj_set_style_text_font(ui_news_time, &ui_font_font3, LV_PART_MAIN | LV_STATE_DEFAULT);

      ui_news_date = lv_label_create(ui_screen_news);
      lv_obj_set_pos(ui_news_date, 190, 4);
      lv_label_set_text(ui_news_date, "");

      ui_infobar4 = lv_label_create(ui_screen_news);
      ui_infobar_init(ui_infobar4);
      lv_obj_set_pos(ui_infobar4, 190, 36);

      ui_wbgt_infobar4 = lv_label_create(ui_screen_news);
      ui_wbgt_infobar_init(ui_wbgt_infobar4);
      lv_obj_set_pos(ui_wbgt_infobar4, 190, 64);

      ui_news_panel = lv_obj_create(ui_screen_news);
      lv_obj_remove_style_all(ui_news_panel);
      lv_obj_set_pos(ui_news_panel, 0, NEWS_HEADER_HEIGHT);
      lv_obj_set_size(ui_news_panel, 480, NEWS_PANEL_HEIGHT);
      lv_obj_set_style_pad_hor(ui_news_panel, NEWS_PAD, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_border_width(ui_news_panel, 1, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_border_side(ui_news_panel, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_border_color(ui_news_panel, lv_color_hex(0x4A5560), LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_border_opa(ui_news_panel, 255, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_pad_row(ui_news_panel, 6, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_flex_flow(ui_news_panel, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_scroll_dir(ui_news_panel, LV_DIR_VER);
      lv_obj_set_scrollbar_mode(ui_news_panel, LV_SCROLLBAR_MODE_OFF);
      lv_obj_add_event_cb(ui_news_panel, __panel_event_cb, LV_EVENT_ALL, NULL);

      ui_news_updated = lv_label_create(ui_news_panel);
      lv_label_set_text(ui_news_updated, "");
      lv_obj_set_style_text_color(ui_news_updated, lv_color_hex(0xA0A8B0), LV_PART_MAIN | LV_STATE_DEFAULT);

      ui_news_list = lv_obj_create(ui_news_panel);
      lv_obj_remove_style_all(ui_news_list);
      lv_obj_set_size(ui_news_list, NEWS_LINE_WIDTH, LV_SIZE_CONTENT);
      lv_obj_clear_flag(ui_news_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE); /// Flags
      lv_obj_set_style_pad_row(ui_news_list, 6, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_style_text_line_space(ui_news_list, 4, LV_PART_MAIN | LV_STATE_DEFAULT);
      lv_obj_set_flex_flow(ui_news_list, LV_FLEX_FLOW_COLUMN);

      ui_news_set("WiFiにつながると、気象ニュースを表示します", "");

      ui_scrolldots_create(ui_screen_news, 2);

      lv_obj_add_event_cb(ui_screen_news, ui_event_screen_news, LV_EVENT_ALL, NULL);
      lv_timer_create(__scroll_timer_cb, NEWS_SCROLL_PERIOD_MS, NULL);
}
