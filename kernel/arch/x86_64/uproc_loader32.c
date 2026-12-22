/* M1-06: ELF32（i386）用户程序加载路径。
 *
 * 与 uproc_loader64.c 平行的最小实现：
 *   读文件 → elf32 校验 → PIE/ET_EXEC 判定 → 兼容区预留 VA
 *   → 主程序偏置铺开 → 可选 ld-linux.so.2 装进库区。
 * 初始栈、TLS 预留、页表建立仍由 user_process.c 负责；32 位初始栈是
 * 下一步（本文件先把「ELF32 能被识别并进入 32 位用户态」打通）。
 */
#include <stdint.h>
#include <stddef.h>
#include "elf64.h"
#include "elf32.h"
#include "uproc.h"
#include "uproc_loader64.h"

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t v);
extern void *kmalloc(uint32_t size);
extern void kfree(void *p);
extern int ext2_64_read_file(const char *path, uint8_t *buf, int max_size);
extern int ext2_64_stat(const char *path, uint32_t *size, uint8_t *isdir);

#define ELF32_UWIN_START 0x40000000ULL

static void puts32(const char *s) { vga_puts(s); }

int uproc64_load_image32(const char *path, uproc_image_t *img)
{
    for (unsigned int i = 0; i < sizeof(*img); i++) ((uint8_t *)img)[i] = 0;

    puts32("[ELF32] exec: ");
    vga_puts(path);
    vga_puts("\n");

    uint8_t hdr[64];
    int hs = ext2_64_read_file(path, hdr, sizeof(hdr));
    if (hs < 64) {
        puts32("[ELF32] ERROR: cannot read file\n");
        return HEPU_E_NOENT;
    }

    uint32_t fsz = 0;
    uint8_t isdir = 0;
    if (ext2_64_stat(path, &fsz, &isdir) != 0 || isdir || fsz < 64 || fsz > (16u << 20)) {
        fsz = 0;
    }
    uint32_t alloc = fsz ? fsz : (2u << 20);
    uint8_t *buf = (uint8_t *)kmalloc(alloc);
    if (!buf) {
        puts32("[ELF32] ERROR: kmalloc failed\n");
        return HEPU_E_NOMEM;
    }
    for (int i = 0; i < hs; i++) buf[i] = hdr[i];
    int got = ext2_64_read_file(path, buf, (int)alloc);
    if (got < 64) {
        puts32("[ELF32] ERROR: cannot read file\n");
        kfree(buf);
        return HEPU_E_NOENT;
    }

    if (elf32_verify(buf) != 0) {
        puts32("[ELF32] ERROR: invalid ELF32 header\n");
        kfree(buf);
        return HEPU_E_LOAD;
    }

    int etype = elf32_get_type(buf);
    uint64_t entry = elf32_get_entry(buf);
    uint64_t link = elf32_link_base(buf, (uint64_t)got);
    int is_pie = (etype == 3);

    vga_puts("[ELF32] type=");
    vga_put_hex((uint64_t)etype);
    vga_puts(" entry=");
    vga_put_hex(entry);
    vga_puts(" link=");
    vga_put_hex(link);
    vga_puts("\n");

    if (!is_pie && link && link < ELF32_UWIN_START) {
        puts32("[ELF32] ERROR: ET_EXEC linked outside Hepu user window\n");
        kfree(buf);
        return HEPU_E_LOAD;
    }

    uint64_t map_base = 0;
    if (is_pie) {
        uint64_t need = elf32_image_size(buf, (uint64_t)got);
        if (!need) {
            puts32("[ELF32] ERROR: bad PIE layout\n");
            kfree(buf);
            return HEPU_E_LOAD;
        }
        map_base = uproc_va_alloc_pending(VA_COMPAT_BASE, VA_COMPAT_END, need);
        if (!map_base) {
            puts32("[ELF32] ERROR: no VA space for PIE\n");
            kfree(buf);
            return HEPU_E_NOMEM;
        }
    }

    void *loaded = elf32_load_biased(buf, (uint64_t)got, map_base);
    if (!loaded) {
        puts32("[ELF32] ERROR: load failed\n");
        if (map_base) uproc_va_free_pending(map_base);
        kfree(buf);
        return HEPU_E_LOAD;
    }

    uint64_t code_vaddr = g_elf_last_code_start;
    uint64_t entry_vaddr = g_elf_last_entry;
    uint64_t code_size = g_elf_last_load_size;

    /* 解释器（i386 ld.so）是可选的：没有 PT_INTERP 的 raw 探针直接跑。 */
    int has_interp = elf32_has_interp(buf, (uint64_t)got);
    void *interp_loaded = NULL;
    uint64_t interp_size = 0, interp_base = 0, interp_entry = 0;
    uint64_t interp_page_count = 0;
    uint8_t *interp_page_prot = NULL;
    const char *ipath = NULL;
    if (has_interp) {
        ipath = elf32_find_interp(buf, (uint64_t)got);
        if (!ipath || ipath[0] != '/') {
            puts32("[ELF32] ERROR: PT_INTERP invalid\n");
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_LOAD;
        }
        vga_puts("[ELF32] interpreter=");
        vga_puts(ipath);
        vga_puts("\n");

        uint32_t isz = 0; uint8_t idir = 0;
        if (ext2_64_stat(ipath, &isz, &idir) != 0 || idir || isz < 64 || isz > (8u << 20)) {
            puts32("[ELF32] ERROR: cannot stat interpreter\n");
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_NOENT;
        }
        uint8_t *ibuf = (uint8_t *)kmalloc(isz);
        if (!ibuf) {
            puts32("[ELF32] ERROR: OOM interpreter\n");
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_NOMEM;
        }
        int igot = ext2_64_read_file(ipath, ibuf, (int)isz);
        if (igot < 64 || elf32_verify(ibuf) != 0) {
            puts32("[ELF32] ERROR: bad interpreter image\n");
            kfree(ibuf);
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_LOAD;
        }
        uint64_t need = elf32_image_size(ibuf, (uint64_t)igot);
        if (!need) {
            puts32("[ELF32] ERROR: bad interpreter layout\n");
            kfree(ibuf);
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_LOAD;
        }
        interp_base = uproc_va_alloc_pending(VA_LIB_BASE, VA_LIB_END, need);
        if (!interp_base) {
            puts32("[ELF32] ERROR: no VA space for interpreter\n");
            kfree(ibuf);
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_NOMEM;
        }
        interp_loaded = elf32_load_biased(ibuf, (uint64_t)igot, interp_base);
        if (!interp_loaded) {
            puts32("[ELF32] ERROR: interpreter load failed\n");
            uproc_va_free_pending(interp_base);
            kfree(ibuf);
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_LOAD;
        }
        interp_size = g_elf_last_load_size;
        interp_entry = g_elf_last_entry;
        /* H3：32 位解释器同样按 PT_LOAD p_flags 生成逐页权限位图。 */
        interp_page_count = (interp_size + 4095) / 4096;
        if (interp_page_count == 0 || interp_page_count > 4096) {
            puts32("[ELF32] ERROR: bad interpreter image size\n");
            uproc_va_free_pending(interp_base);
            kfree(interp_loaded);
            kfree(ibuf);
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_LOAD;
        }
        interp_page_prot = (uint8_t *)kmalloc((uint32_t)interp_page_count);
        if (!interp_page_prot) {
            puts32("[ELF32] ERROR: OOM interpreter prot map\n");
            uproc_va_free_pending(interp_base);
            kfree(interp_loaded);
            kfree(ibuf);
            if (map_base) uproc_va_free_pending(map_base);
            kfree(loaded); kfree(buf);
            return HEPU_E_NOMEM;
        }
        uint64_t iorigin = elf32_link_base(ibuf, (uint64_t)igot);
        for (uint64_t pg = 0; pg < interp_page_count; pg++) {
            uint8_t pp = ELF_PROT_READ;
            if (elf_image_page_prot(ibuf, (uint64_t)igot, iorigin, interp_base,
                                    interp_base + pg * 4096, &pp) != 1 || !pp)
                pp = ELF_PROT_READ;
            interp_page_prot[pg] = pp;
        }
        kfree(ibuf);
    }

    img->loaded = loaded;
    img->code_vaddr = code_vaddr;
    img->image_origin = link;
    img->entry_vaddr = has_interp ? interp_entry : entry_vaddr;
    img->exec_code_size = code_size;
    img->at_entry_vaddr = entry_vaddr;
    img->env_type = ENV_LINUX32;
    img->has_interp = has_interp;
    img->interp_loaded = interp_loaded;
    img->interp_load_size = interp_size;
    img->interp_code_vaddr = interp_base;
    img->interp_page_prot = interp_page_prot;
    img->interp_page_count = interp_page_count;
    img->map_base = map_base;
    img->elf_buffer = buf;
    img->file_size = (uint64_t)got;

    vga_puts("[ELF32] ready: code=");
    vga_put_hex(code_vaddr);
    vga_puts(" entry=");
    vga_put_hex(img->entry_vaddr);
    vga_puts(" size=");
    vga_put_hex(code_size);
    vga_puts("\n");
    return 0;
}
