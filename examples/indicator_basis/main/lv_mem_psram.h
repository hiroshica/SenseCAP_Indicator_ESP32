#ifndef LV_MEM_PSRAM_H
#define LV_MEM_PSRAM_H

// LVGLのメモリーをPSRAMに置く(CMakeLists.txtでLVGLの全ファイルに読み込ませる)。
// 小さいmallocは内蔵RAMを使うので、画面が増えるとTLS通信のDMA用メモリーが足りなくなるため

#include "esp_heap_caps.h"

#define LV_MEM_CUSTOM_ALLOC(size)       heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT)
#define LV_MEM_CUSTOM_REALLOC(p, size)  heap_caps_realloc_prefer(p, size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT)
#define LV_MEM_CUSTOM_FREE(p)           heap_caps_free(p)

// LVGLのassert(メモリー不足など)で止まったままにならないよう、abortして再起動させる。
// 標準ではwhile(1)で止まり、画面が固まったり真っ黒になったままになる
#include <stdlib.h>
#define LV_ASSERT_HANDLER               abort();

#endif
