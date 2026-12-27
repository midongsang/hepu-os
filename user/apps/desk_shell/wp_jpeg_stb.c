/* stb_image JPEG-only 编译单元：不引入 ulib.h，避免与工具链 stdlib/string 头冲突。
 * 内存由 wp_jpeg.c 的 wpj_alloc/free 提供（16MB brk arena，每次解码重置）。 */
#define memcpy wpj_memcpy
#define memset wpj_memset
#include <stddef.h>
#include <stdint.h>

extern void *wpj_alloc(size_t n);
extern void wpj_free(void *p);
extern void *wpj_realloc_sized(void *p, size_t oldsz, size_t newsz);

#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_NO_SIMD
#define STBI_NO_STDIO
#define STBI_NO_PNG
#define STBI_NO_BMP
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_JPEG
#define STBI_MAX_DIMENSIONS 1600
#define STBI_MALLOC(sz) wpj_alloc(sz)
#define STBI_REALLOC_SIZED(p, oldsz, newsz) wpj_realloc_sized(p, oldsz, newsz)
#define STBI_FREE(p) wpj_free(p)
#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb/stb_image.h"

void *wpj_memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = (unsigned char *)d;
    const unsigned char *b = (const unsigned char *)s;
    while (n--) *a++ = *b++;
    return d;
}

void *wpj_memset(void *d, int c, size_t n)
{
    unsigned char *a = (unsigned char *)d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}

int wpj_stb_decode(const unsigned char *data, int len, int *w, int *h, void **pixels)
{
    int comp = 0;
    unsigned char *p = stbi_load_from_memory(data, len, w, h, &comp, 4);
    if (!p) return 0;
    *pixels = (void *)p;
    return 1;
}

const char *wpj_stb_fail(void)
{
    const char *r = stbi_failure_reason();
    return r ? r : "decode failed";
}
