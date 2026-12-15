// The player's SMM1 dump and the files generated from it for the host-drawn 100 Mario screens (smm1_data.c).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Generates the cache at the first call if needed and installs the layout loader; false: no SMM1 dump.
bool smm1_data_open(void);
// The SMM1 screens' files are there (smm1_data_open found or made them), without trying: for the game thread
bool smm1_data_ready(void);
// The files have Super Expert (the dump has the update, v208); the base game alone has Easy, Normal and Expert only
bool smm1_has_super_expert(void);
uint8_t *smm1_read_file(const char *path, size_t *n);
uint8_t *smm1_common_msbt(const char *group_and_name, size_t *n);  // "Network/Nwk_Message" -> CommonMsg table
uint8_t *smm1_model(const char *name, size_t *n);  // "M1_Object_peach" -> its BFRES (malloc'd)
uint8_t *smm1_sound_file(const char *name, size_t *n);  // "BGM_100MarioMap" -> its BFSTM (or BARS archive)
// The dump itself (finds it on first use): a file under content/ (newest title first), and the names in a content/
// folder that start with a prefix (every title; malloc'd, count returned)
uint8_t *smm1_dump_read(const char *rel, size_t *n);
int smm1_dump_list(const char *reldir, const char *prefix, char (**names)[96]);
