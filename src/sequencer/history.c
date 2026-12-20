// Placeholder until seq_theory lands Phase 3 (keeps the tree building). Replace wholesale.
#include "history.h"

void cc_history_init(void)
{
}
void cc_history_begin(const cc_song_t *song, const cc_cmd_info_t *info)
{
	(void)song;
	(void)info;
}
void cc_history_commit(const cc_song_t *song)
{
	(void)song;
}
bool cc_history_undo(cc_song_t *song, cc_history_flash_t *flash)
{
	(void)song;
	(void)flash;
	return false;
}
bool cc_history_redo(cc_song_t *song, cc_history_flash_t *flash)
{
	(void)song;
	(void)flash;
	return false;
}
uint32_t cc_history_count(void)
{
	return 0;
}
uint32_t cc_history_redo_count(void)
{
	return 0;
}
const cc_cmd_info_t *cc_history_peek(uint32_t i)
{
	(void)i;
	return 0;
}
const cc_cmd_info_t *cc_history_peek_redo(void)
{
	return 0;
}
void cc_history_clear(void)
{
}
bool cc_history_init_ok(void)
{
	return true;
}
