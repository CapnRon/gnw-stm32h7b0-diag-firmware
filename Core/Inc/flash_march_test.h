#ifndef _FLASH_MARCH_TEST_H_
#define _FLASH_MARCH_TEST_H_

// flash-test branch: destructively march-tests
//   - the unused sectors of internal flash bank1, beyond this firmware's own image
//   - the entirety of internal flash bank2 (undocumented by ST, but real --
//     see /root/ubuntu-openocd-git-builder/0001-Extend-bank1-and-enable-bank2-of-STM32H7B0VBTx.patch)
//   - the entirety of external QSPI/OSPI NOR flash (detected via JEDEC ID)
//
// This build carries no assets in external flash and boots from bank1
// only, so both bank2 and the whole external chip are safe to erase.
//
// Must be called after OSPI_Init(). Draws progress and a paged
// failure-address report to the LCD, and logs every failure via printf
// (captured in logbuf). Never aborts early on a failing region -- it
// always finishes the full sweep of every region so a single bad sector
// or chip doesn't hide problems elsewhere.
void flash_march_test_run(void);

#endif
