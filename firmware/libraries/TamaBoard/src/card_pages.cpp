#include "card_pages.h"

#include "board_games.h"

#include <Arduino.h>
#include <diskio_impl.h>
#include <esp_heap_caps.h>
#include <ff.h>

constexpr uint32_t SECTOR = 512, TABLE_SECTORS = 8;  // the card's table is read 4 KB at a time

CardPages::~CardPages() {
  free(firstSector);
}

void CardPages::end() {
  if (firstSector)
    memset(firstSector, 0, pageCount * sizeof(uint32_t));
  found = 0;
}

bool CardPages::read(uint32_t page, void *out, uint32_t count) const {
  if (!count || page + count > pageCount || !has(page))
    return false;
  for (uint32_t i = 1; i < count; i++) {
    if (firstSector[page + i] != firstSector[page] + i * pageSectors)
      return false;
  }
  return disk_read(drive, (BYTE *)out, firstSector[page], count * pageSectors) == RES_OK;
}

int CardPages::begin(const char *path, uint32_t firstByte, uint32_t pageBytes, uint32_t pages, uint32_t clustersBelow) {
  if (firstSector && pages != pageCount) {
    free(firstSector);
    firstSector = nullptr;
  }
  pageCount = pages;
  pageSectors = pageBytes / SECTOR;
  if (!firstSector)
    firstSector = (uint32_t *)heap_caps_malloc(pages * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
  end();
  FIL *f = (FIL *)heap_caps_calloc(1, sizeof(FIL), MALLOC_CAP_SPIRAM);
  uint8_t *table = (uint8_t *)heap_caps_malloc(TABLE_SECTORS * SECTOR, MALLOC_CAP_SPIRAM);
  uint8_t *a = (uint8_t *)heap_caps_malloc(pageBytes, MALLOC_CAP_SPIRAM), *b = (uint8_t *)heap_caps_malloc(pageBytes, MALLOC_CAP_SPIRAM);
  char full[BOARD_BESIDE_BYTES];
  snprintf(full, sizeof full, "0:%s", path);  // the only card, and the only file system in these apps
  if (firstSector && f && table && a && b && firstByte % SECTOR == 0 && pageSectors && f_open(f, full, FA_READ) == FR_OK) {
    const FATFS *fs = f->obj.fs;
    const bool fat32 = fs->fs_type == FS_FAT32;
    const uint32_t inCluster = fs->csize, fileSectors = (uint32_t)(f_size(f) / SECTOR);
    const uint32_t clusters = (fileSectors + inCluster - 1) / inCluster, inTableSector = SECTOR / (fat32 ? 4 : 2);
    drive = fs->pdrv;
    clusterSize = inCluster * SECTOR;
    if (clusterSize < clustersBelow && fs->ssize == SECTOR && (fat32 || fs->fs_type == FS_FAT16)) {
      uint32_t cluster = f->obj.sclust, tableAt = 0, tableCount = 0;  // the sectors of the card's table that are in `table`
      uint32_t before = 0, runFrom = 0;                               // where the clusters that lie together began, in sectors of the file
      uint32_t page = 0;                                              // the first page whose end was not reached yet
      for (uint32_t c = 0; c < clusters && cluster >= 2 && cluster < fs->n_fatent; c++) {
        const uint32_t at = (uint32_t)fs->database + (cluster - 2) * inCluster, fileAt = c * inCluster;
        if (!c || at != before + inCluster)
          runFrom = fileAt;
        before = at;
        for (; page < pages; page++) {
          const uint32_t first = firstByte / SECTOR + page * pageSectors, last = first + pageSectors - 1;
          if (last >= fileAt + inCluster || last >= fileSectors)
            break;
          if (first >= runFrom) {
            firstSector[page] = at + (last - fileAt) - (pageSectors - 1);
            found++;
          }
        }
        const uint32_t entryAt = (uint32_t)fs->fatbase + cluster / inTableSector, entry = cluster % inTableSector;
        if (entryAt < tableAt || entryAt >= tableAt + tableCount) {
          tableAt = entryAt;
          tableCount = min<uint32_t>(TABLE_SECTORS, (uint32_t)(fs->fatbase + fs->fsize) - entryAt);
          if (disk_read(drive, table, tableAt, tableCount) != RES_OK)
            break;
        }
        const uint8_t *sector = table + (entryAt - tableAt) * SECTOR;
        cluster = fat32 ? ((const uint32_t *)sector)[entry] & 0x0FFFFFFF : ((const uint16_t *)sector)[entry];
      }
      // Held against the file system before anything depends on it: the first of the pages and the last.
      int32_t check[2] = {-1, -1};
      for (uint32_t p = 0; p < pages; p++) {
        if (firstSector[p]) {
          check[1] = (int32_t)p;
          if (check[0] < 0)
            check[0] = (int32_t)p;
        }
      }
      for (int32_t p : check) {
        UINT got = 0;
        if (p < 0 || !found)
          break;
        if (!read((uint32_t)p, a) || f_lseek(f, firstByte + (FSIZE_t)p * pageBytes) != FR_OK || f_read(f, b, pageBytes, &got) != FR_OK ||
            got != pageBytes || memcmp(a, b, pageBytes))
          end();
      }
    }
    f_close(f);
  }
  free(f);
  free(table);
  free(a);
  free(b);
  return found;
}
