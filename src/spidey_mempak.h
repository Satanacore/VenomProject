#pragma once

#include <cstdint>
#include "recomp.h"

#ifdef __cplusplus
extern "C" {
#endif

// Virtual N64 Controller Pak (32 KB MemPak) backed by config/saves/spidey_mempak.sav
void spidey_pfs_is_plug(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_init_pak(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_free_blocks(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_num_files(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_file_state(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_find_file(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_allocate_file(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_delete_file(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_read_write_file(uint8_t* rdram, recomp_context* ctx);
void spidey_pfs_repair_id(uint8_t* rdram, recomp_context* ctx);

#ifdef __cplusplus
}
#endif
