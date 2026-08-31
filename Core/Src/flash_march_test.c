#include "flash_march_test.h"

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "stm32h7xx_hal.h"
#include "gw_flash.h"
#include "gw_linker.h"
#include "gw_lcd.h"
#include "gw_buttons.h"
#include "main.h"
#include "odroid_overlay.h"
#include "odroid_colors.h"

/* ---------------------------------------------------------------------
 * Internal flash geometry.
 *
 * Nintendo's actual STM32H7B0VBTx die (idcode 0x10016480) is genuinely
 * dual-bank, 256KB/bank (32 x 8KB sectors/bank) -- double what ST's
 * public "value line" datasheet documents (128KB, single bank). This is
 * independently verified by the patched openocd-git build already
 * installed for this project:
 *   /root/ubuntu-openocd-git-builder/0001-Extend-bank1-and-enable-bank2-of-STM32H7B0VBTx.patch
 * which special-cases exactly this idcode to has_dual_bank=true,
 * flash_size_in_kb=256. Makefile.common patches FLASH_END in the fetched
 * CMSIS header to match, so HAL_FLASH_Program's address-based bank2
 * detection (IS_FLASH_PROGRAM_ADDRESS_BANK2) actually works.
 * ------------------------------------------------------------------- */
#define INTFLASH_BANK1_BASE        0x08000000UL
#define INTFLASH_BANK2_BASE        0x08100000UL
#define INTFLASH_SECTOR_SIZE       0x2000UL   /* 8KB, matches CMSIS FLASH_SECTOR_SIZE */
#define INTFLASH_SECTORS_PER_BANK  32U        /* 256KB / 8KB */

#define WORDS_PER_FLASHWORD  FLASH_NB_32BITWORD_IN_FLASHWORD /* 4 (128-bit flash word) */
#define BYTES_PER_FLASHWORD  (WORDS_PER_FLASHWORD * 4U)

#define MAX_REPORTED_FAILURES 48

typedef enum {
    REGION_INTFLASH_BANK1,
    REGION_INTFLASH_BANK2,
    REGION_EXTFLASH,
    REGION_COUNT,
} region_id_t;

static const char *region_name(region_id_t r)
{
    switch (r) {
    case REGION_INTFLASH_BANK1: return "INT BANK1";
    case REGION_INTFLASH_BANK2: return "INT BANK2";
    case REGION_EXTFLASH:       return "EXT FLASH";
    default:                    return "?";
    }
}

typedef struct {
    region_id_t region;
    uint32_t    address;
    uint32_t    expected;
    uint32_t    actual;
} failure_t;

static failure_t failures[MAX_REPORTED_FAILURES];
static uint32_t  failure_count = 0;             // clamped to MAX_REPORTED_FAILURES, backs the on-screen list
static uint32_t  region_failure_totals[REGION_COUNT] = {0}; // real totals, unclamped -- also fully logged via printf

static void record_failure(region_id_t region, uint32_t address, uint32_t expected, uint32_t actual)
{
    region_failure_totals[region]++;
    printf("MARCH FAIL [%s] addr=0x%08lx exp=0x%08lx got=0x%08lx\n",
           region_name(region), (unsigned long)address, (unsigned long)expected, (unsigned long)actual);
    if (failure_count < MAX_REPORTED_FAILURES) {
        failures[failure_count].region = region;
        failures[failure_count].address = address;
        failures[failure_count].expected = expected;
        failures[failure_count].actual = actual;
        failure_count++;
    }
}

static uint32_t total_failures(void)
{
    return region_failure_totals[REGION_INTFLASH_BANK1]
         + region_failure_totals[REGION_INTFLASH_BANK2]
         + region_failure_totals[REGION_EXTFLASH];
}

/* ---------------------------------------------------------------------
 * Progress display
 * ------------------------------------------------------------------- */
static uint32_t last_draw_ms = 0;

static void draw_progress(const char *label, uint32_t done, uint32_t total)
{
    uint32_t now = HAL_GetTick();
    if (now - last_draw_ms < 100 && done < total) {
        return; // throttle -- external flash alone can be thousands of chunks
    }
    last_draw_ms = now;

    char line[40];
    odroid_overlay_draw_fill_rect(0, 0, GW_LCD_WIDTH, GW_LCD_HEIGHT, C_BLACK);
    odroid_overlay_draw_text(8, 40, GW_LCD_WIDTH - 16, "FLASH MARCH TEST", C_WHITE, C_BLACK);
    odroid_overlay_draw_text(8, 60, GW_LCD_WIDTH - 16, label, C_YELLOW, C_BLACK);
    sprintf(line, "progress: %lu / %lu", (unsigned long)done, (unsigned long)total);
    odroid_overlay_draw_text(8, 80, GW_LCD_WIDTH - 16, line, C_WHITE, C_BLACK);
    sprintf(line, "failures: %lu", (unsigned long)total_failures());
    odroid_overlay_draw_text(8, 96, GW_LCD_WIDTH - 16, line,
                                   total_failures() ? C_RED : C_GREEN, C_BLACK);
    lcd_sync();
    lcd_swap();
}

/* ---------------------------------------------------------------------
 * Word patterns shared by both internal and external flash tests.
 * Adapted for NOR/EEPROM-style flash: unlike RAM, individual bits can
 * only go 1->0 by programming and only go back 0->1 by erasing a whole
 * sector, so a literal bit-level March C- (arbitrary read/write/read at
 * every step) isn't possible. Instead each sector/chunk gets erased,
 * then run through several erase+program+verify passes with different
 * patterns:
 *   - erase-check:      confirms every bit actually reads back 1s (stuck-at-0)
 *   - checkerboard A/B:  0xAA/0x55 in alternating words, then the bit
 *                        complement -- catches stuck-at-1 bits and
 *                        adjacent-bit coupling faults
 *   - address-in-data:  each word holds its own address -- every word is
 *                        unique, so an address-line/decoder fault (which
 *                        makes one address alias another) shows up as a
 *                        distinct mismatch a repeating pattern can't
 *                        catch
 * Each pattern is verified both ascending and descending to also catch
 * some sequencing-dependent decoder faults.
 * ------------------------------------------------------------------- */
typedef uint32_t (*word_pattern_fn_t)(uint32_t byte_address);

static uint32_t pattern_checkerboard_a(uint32_t addr) { return ((addr >> 2) & 1) ? 0x55555555UL : 0xAAAAAAAAUL; }
static uint32_t pattern_checkerboard_b(uint32_t addr) { return ((addr >> 2) & 1) ? 0xAAAAAAAAUL : 0x55555555UL; }
static uint32_t pattern_address(uint32_t addr)        { return addr; }

/* ---------------------------------------------------------------------
 * Internal flash (bank1 unused tail + all of bank2)
 * ------------------------------------------------------------------- */
static bool intflash_erase_sector(uint32_t bank, uint32_t sector)
{
    FLASH_EraseInitTypeDef erase = {
        .TypeErase = FLASH_TYPEERASE_SECTORS,
        .Banks     = bank,
        .Sector    = sector,
        .NbSectors = 1,
        // No VoltageRange/PSIZE field: this device's flash controller
        // (H7A3/H7Bx family, no FLASH_CR_PSIZE) has no configurable
        // program/erase width -- confirmed in the real HAL source
        // (FLASH_MassErase does UNUSED(VoltageRange) whenever
        // FLASH_CR_PSIZE isn't defined for the target).
    };
    uint32_t sector_error = 0;
    return HAL_FLASHEx_Erase(&erase, &sector_error) == HAL_OK;
}

static bool intflash_program_pattern(uint32_t base, uint32_t size, word_pattern_fn_t fn)
{
    uint32_t buf[WORDS_PER_FLASHWORD];
    for (uint32_t off = 0; off < size; off += BYTES_PER_FLASHWORD) {
        uint32_t addr = base + off;
        for (uint32_t w = 0; w < WORDS_PER_FLASHWORD; w++) {
            buf[w] = fn(addr + w * 4);
        }
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_FLASHWORD, addr, (uint32_t)buf) != HAL_OK) {
            return false;
        }
    }
    return true;
}

static void intflash_verify(region_id_t region, uint32_t base, uint32_t size,
                             word_pattern_fn_t fn, uint32_t expected_if_null, bool descending)
{
    SCB_InvalidateDCache_by_Addr((uint32_t *)base, size);
    if (!descending) {
        for (uint32_t off = 0; off < size; off += 4) {
            uint32_t addr = base + off;
            uint32_t expected = fn ? fn(addr) : expected_if_null;
            uint32_t actual = *(volatile uint32_t *)addr;
            if (actual != expected) {
                record_failure(region, addr, expected, actual);
            }
        }
    } else {
        for (uint32_t off = size; off > 0; off -= 4) {
            uint32_t addr = base + off - 4;
            uint32_t expected = fn ? fn(addr) : expected_if_null;
            uint32_t actual = *(volatile uint32_t *)addr;
            if (actual != expected) {
                record_failure(region, addr, expected, actual);
            }
        }
    }
}

static void intflash_test_sector(region_id_t region, uint32_t bank, uint32_t sector)
{
    uint32_t base = ((bank == FLASH_BANK_1) ? INTFLASH_BANK1_BASE : INTFLASH_BANK2_BASE)
                    + sector * INTFLASH_SECTOR_SIZE;

    if (!intflash_erase_sector(bank, sector)) {
        record_failure(region, base, 0 /* erase command */, 1 /* erase command failed */);
        return;
    }
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, NULL, 0xFFFFFFFFUL, false);

    intflash_program_pattern(base, INTFLASH_SECTOR_SIZE, pattern_checkerboard_a);
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, pattern_checkerboard_a, 0, false);
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, pattern_checkerboard_a, 0, true);

    intflash_erase_sector(bank, sector);
    intflash_program_pattern(base, INTFLASH_SECTOR_SIZE, pattern_checkerboard_b);
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, pattern_checkerboard_b, 0, false);
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, pattern_checkerboard_b, 0, true);

    intflash_erase_sector(bank, sector);
    intflash_program_pattern(base, INTFLASH_SECTOR_SIZE, pattern_address);
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, pattern_address, 0, false);
    intflash_verify(region, base, INTFLASH_SECTOR_SIZE, pattern_address, 0, true);

    // Leave the sector erased so a later reflash doesn't have to fight stale test data.
    intflash_erase_sector(bank, sector);
}

static uint32_t bank1_first_unused_sector(void)
{
    uint32_t used_end = (uint32_t)&__flash_end__;
    uint32_t used_bytes = used_end - INTFLASH_BANK1_BASE;
    return (used_bytes + INTFLASH_SECTOR_SIZE - 1) / INTFLASH_SECTOR_SIZE;
}

static void intflash_test_run(void)
{
    HAL_FLASH_Unlock(); // with DUAL_BANK defined, unlocks both CR1 and CR2

    uint32_t bank1_start = bank1_first_unused_sector();
    uint32_t bank1_sectors = (bank1_start < INTFLASH_SECTORS_PER_BANK) ? (INTFLASH_SECTORS_PER_BANK - bank1_start) : 0;
    uint32_t total = bank1_sectors + INTFLASH_SECTORS_PER_BANK;
    uint32_t done = 0;

    char label[40];
    for (uint32_t s = bank1_start; s < INTFLASH_SECTORS_PER_BANK; s++) {
        sprintf(label, "bank1 sector %lu/%u", (unsigned long)s, INTFLASH_SECTORS_PER_BANK - 1);
        draw_progress(label, done, total);
        intflash_test_sector(REGION_INTFLASH_BANK1, FLASH_BANK_1, s);
        done++;
    }
    for (uint32_t s = 0; s < INTFLASH_SECTORS_PER_BANK; s++) {
        sprintf(label, "bank2 sector %lu/%u", (unsigned long)s, INTFLASH_SECTORS_PER_BANK - 1);
        draw_progress(label, done, total);
        intflash_test_sector(REGION_INTFLASH_BANK2, FLASH_BANK_2, s);
        done++;
    }
    draw_progress("internal flash done", total, total);

    HAL_FLASH_Lock();
}

/* ---------------------------------------------------------------------
 * External QSPI/OSPI NOR flash: detect -> verify -> full-chip march test
 * ------------------------------------------------------------------- */
#define EXTFLASH_CHUNK_MAX (64UL * 1024UL) // covers every erase_sizes[0] in gw_flash.c's jedec_map (up to 64kB)
// Too big for DTCMRAM (128KB total, already tight). RAM_EMU (656KB) is
// free in this diagnostic build -- see the ._diag_ram_emu comment in
// STM32H7B0VBTx_FLASH.ld, same section main.c's snd_dbuf already uses.
static uint8_t extflash_chunk_buf[EXTFLASH_CHUNK_MAX] __attribute__((aligned(32), section(".diag_ram_emu")));

static uint32_t extflash_pattern_word(uint32_t addr, int kind)
{
    switch (kind) {
    case 0:  return ((addr >> 2) & 1) ? 0x55555555UL : 0xAAAAAAAAUL;
    case 1:  return ((addr >> 2) & 1) ? 0xAAAAAAAAUL : 0x55555555UL;
    default: return addr;
    }
}

static void extflash_fill_pattern(uint8_t *buf, uint32_t base_addr, uint32_t size, int kind)
{
    for (uint32_t off = 0; off < size; off += 4) {
        uint32_t word = extflash_pattern_word(base_addr + off, kind);
        memcpy(&buf[off], &word, 4);
    }
}

static void extflash_verify(uint32_t base_addr, uint32_t size, int kind, uint32_t erased_value, bool descending)
{
    OSPI_EnableMemoryMappedMode();
    volatile uint8_t *mapped = (volatile uint8_t *)&__EXTFLASH_BASE__ + base_addr;
    SCB_InvalidateDCache_by_Addr((uint32_t *)mapped, size);

    if (!descending) {
        for (uint32_t off = 0; off < size; off += 4) {
            uint32_t addr = base_addr + off;
            uint32_t expected = (kind >= 0) ? extflash_pattern_word(addr, kind) : erased_value;
            uint32_t actual;
            memcpy(&actual, (const void *)(mapped + off), 4);
            if (actual != expected) {
                record_failure(REGION_EXTFLASH, addr, expected, actual);
            }
        }
    } else {
        for (uint32_t off = size; off > 0; off -= 4) {
            uint32_t addr = base_addr + off - 4;
            uint32_t expected = (kind >= 0) ? extflash_pattern_word(addr, kind) : erased_value;
            uint32_t actual;
            memcpy(&actual, (const void *)(mapped + off - 4), 4);
            if (actual != expected) {
                record_failure(REGION_EXTFLASH, addr, expected, actual);
            }
        }
    }
    OSPI_DisableMemoryMappedMode();
}

static void extflash_test_chunk(uint32_t base_addr, uint32_t chunk_size)
{
    OSPI_EraseSync(base_addr, chunk_size);
    extflash_verify(base_addr, chunk_size, -1, 0xFFFFFFFFUL, false);

    extflash_fill_pattern(extflash_chunk_buf, base_addr, chunk_size, 0);
    OSPI_Program(base_addr, extflash_chunk_buf, chunk_size);
    extflash_verify(base_addr, chunk_size, 0, 0, false);
    extflash_verify(base_addr, chunk_size, 0, 0, true);

    OSPI_EraseSync(base_addr, chunk_size);
    extflash_fill_pattern(extflash_chunk_buf, base_addr, chunk_size, 1);
    OSPI_Program(base_addr, extflash_chunk_buf, chunk_size);
    extflash_verify(base_addr, chunk_size, 1, 0, false);
    extflash_verify(base_addr, chunk_size, 1, 0, true);

    OSPI_EraseSync(base_addr, chunk_size);
    extflash_fill_pattern(extflash_chunk_buf, base_addr, chunk_size, 2);
    OSPI_Program(base_addr, extflash_chunk_buf, chunk_size);
    extflash_verify(base_addr, chunk_size, 2, 0, false);
    extflash_verify(base_addr, chunk_size, 2, 0, true);

    // Leave erased -- this branch never re-flashes assets afterward, but a
    // future reflash of a different build shouldn't have to fight stale data.
    OSPI_EraseSync(base_addr, chunk_size);
}

static void extflash_test_run(void)
{
    const char *name = OSPI_GetFlashName();
    uint32_t size = OSPI_GetFlashSize();
    printf("EXT FLASH detect: %s\n", name);

    if (size == 0) {
        // Unrecognized JEDEC ID -- OSPI_Init() already asserts on an
        // outright dead bus (all-0xFF/all-0x00 ID), so we got here with
        // *some* chip responding, just not one in gw_flash.c's jedec_map.
        // Capacity can't be trusted, so don't loop a destructive erase
        // over an unknown range.
        printf("EXT FLASH: '%s' not in jedec_map, capacity unknown -- skipping destructive test.\n", name);
        record_failure(REGION_EXTFLASH, 0, 1 /* expected: known chip in jedec_map */, 0 /* actual: unrecognized */);
        return;
    }
    printf("EXT FLASH size: %lu bytes\n", (unsigned long)size);

    uint32_t chunk = OSPI_GetSmallestEraseSize();
    if (chunk == 0 || chunk > EXTFLASH_CHUNK_MAX) {
        printf("EXT FLASH: erase size %lu out of expected range -- skipping destructive test.\n", (unsigned long)chunk);
        record_failure(REGION_EXTFLASH, 0, 1 /* expected: erase size <= 64kB */, chunk);
        return;
    }

    // OSPI_Init() leaves memory-mapped mode enabled; every raw command
    // (erase/program/status) asserts it's off first. extflash_verify()
    // re-enables/disables it around each read, so this only needs to
    // happen once, before the first erase below.
    OSPI_DisableMemoryMappedMode();

    uint32_t total_chunks = size / chunk;
    char label[40];
    for (uint32_t i = 0; i < total_chunks; i++) {
        sprintf(label, "ext flash chunk %lu/%lu", (unsigned long)i, (unsigned long)total_chunks - 1);
        draw_progress(label, i, total_chunks);
        extflash_test_chunk(i * chunk, chunk);
    }
    draw_progress("external flash done", total_chunks, total_chunks);

    // Leave the OSPI peripheral the way OSPI_Init() left it, in case
    // anything downstream expects memory-mapped XIP reads to work.
    OSPI_EnableMemoryMappedMode();
}

/* ---------------------------------------------------------------------
 * Paged failure report
 * ------------------------------------------------------------------- */
#define FAILURES_PER_PAGE 6

static void draw_results_page(uint32_t page, uint32_t page_count)
{
    odroid_overlay_draw_fill_rect(0, 0, GW_LCD_WIDTH, GW_LCD_HEIGHT, C_BLACK);

    char line[40];
    sprintf(line, "RESULTS (page %lu/%lu)", (unsigned long)page + 1, (unsigned long)page_count);
    odroid_overlay_draw_text(4, 4, GW_LCD_WIDTH - 8, line, C_WHITE, C_BLACK);

    sprintf(line, "B1:%lu B2:%lu EXT:%lu",
            (unsigned long)region_failure_totals[REGION_INTFLASH_BANK1],
            (unsigned long)region_failure_totals[REGION_INTFLASH_BANK2],
            (unsigned long)region_failure_totals[REGION_EXTFLASH]);
    odroid_overlay_draw_text(4, 16, GW_LCD_WIDTH - 8, line,
                                   total_failures() ? C_RED : C_GREEN, C_BLACK);

    if (failure_count == 0) {
        odroid_overlay_draw_text(4, 40, GW_LCD_WIDTH - 8, "ALL SECTORS PASSED", C_GREEN, C_BLACK);
    } else {
        uint32_t start = page * FAILURES_PER_PAGE;
        uint32_t end = start + FAILURES_PER_PAGE;
        if (end > failure_count) end = failure_count;
        for (uint32_t i = start; i < end; i++) {
            const failure_t *f = &failures[i];
            sprintf(line, "%s 0x%08lx", region_name(f->region), (unsigned long)f->address);
            odroid_overlay_draw_text(4, 32 + (i - start) * 24, GW_LCD_WIDTH - 8, line, C_RED, C_BLACK);
            sprintf(line, "  exp=%08lx got=%08lx", (unsigned long)f->expected, (unsigned long)f->actual);
            odroid_overlay_draw_text(4, 32 + (i - start) * 24 + 10, GW_LCD_WIDTH - 8, line, C_ORANGE, C_BLACK);
        }
        if (region_failure_totals[REGION_INTFLASH_BANK1] + region_failure_totals[REGION_INTFLASH_BANK2]
            + region_failure_totals[REGION_EXTFLASH] > failure_count) {
            sprintf(line, "(+ %lu more, see logbuf)", (unsigned long)(total_failures() - failure_count));
            odroid_overlay_draw_text(4, GW_LCD_HEIGHT - 24, GW_LCD_WIDTH - 8, line, C_YELLOW, C_BLACK);
        }
    }

    odroid_overlay_draw_text(4, GW_LCD_HEIGHT - 12, GW_LCD_WIDTH - 8,
                                   "LEFT/RIGHT: page   A: continue", C_GRAY, C_BLACK);
    lcd_sync();
    lcd_swap();
}

static void show_results_screen(void)
{
    uint32_t page_count = (failure_count + FAILURES_PER_PAGE - 1) / FAILURES_PER_PAGE;
    if (page_count == 0) page_count = 1;
    uint32_t page = 0;
    uint32_t prev_buttons = buttons_get();

    draw_results_page(page, page_count);
    for (;;) {
        uint32_t cur = buttons_get();
        uint32_t pressed = cur & ~prev_buttons;
        prev_buttons = cur;

        if (pressed & B_A) {
            break;
        }
        if (pressed & B_Right) {
            page = (page + 1) % page_count;
            draw_results_page(page, page_count);
        }
        if (pressed & B_Left) {
            page = (page == 0) ? page_count - 1 : page - 1;
            draw_results_page(page, page_count);
        }
        HAL_Delay(30);
    }
}

/* ---------------------------------------------------------------------
 * Entry point
 * ------------------------------------------------------------------- */
void flash_march_test_run(void)
{
    printf("=== flash_march_test_run: start ===\n");

    intflash_test_run();
    extflash_test_run();

    printf("=== flash_march_test_run: done, %lu total failures (bank1=%lu bank2=%lu ext=%lu) ===\n",
           (unsigned long)total_failures(),
           (unsigned long)region_failure_totals[REGION_INTFLASH_BANK1],
           (unsigned long)region_failure_totals[REGION_INTFLASH_BANK2],
           (unsigned long)region_failure_totals[REGION_EXTFLASH]);

    show_results_screen();
}
