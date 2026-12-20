// Placeholder until seq_theory lands (keeps the tree building). Replace wholesale.
#include "theory.h"

static uint64_t rotl(uint64_t x, int k)
{
	return (x << k) | (x >> (64 - k));
}
static uint64_t splitmix(uint64_t *x)
{
	uint64_t z = (*x += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}
void cc_rng_seed(cc_rng_t *rng, uint64_t seed)
{
	for (int i = 0; i < 4; i++)
		rng->s[i] = splitmix(&seed);
}
uint64_t cc_rng_next(cc_rng_t *r)
{
	const uint64_t result = rotl(r->s[1] * 5, 7) * 9;
	const uint64_t t = r->s[1] << 17;
	r->s[2] ^= r->s[0];
	r->s[3] ^= r->s[1];
	r->s[1] ^= r->s[2];
	r->s[0] ^= r->s[3];
	r->s[2] ^= t;
	r->s[3] = rotl(r->s[3], 45);
	return result;
}
float cc_rng_unit(cc_rng_t *rng)
{
	return (float)(cc_rng_next(rng) >> 40) * (1.0f / 16777216.0f);
}
uint32_t cc_rng_range(cc_rng_t *rng, uint32_t n)
{
	return n ? (uint32_t)(cc_rng_next(rng) % n) : 0;
}
uint64_t cc_hash64(uint64_t a, uint64_t b)
{
	uint64_t x = a ^ rotl(b, 29) ^ 0xD6E8FEB86659FD93ull;
	return splitmix(&x);
}
int32_t cc_scale_degree_to_semitone(cc_scale_t scale, int32_t degree)
{
	(void)scale;
	return degree;
}
uint8_t cc_theory_note(const cc_song_t *song, uint32_t track, int32_t pitch)
{
	(void)track;
	int32_t n = 48 + song->root_key + pitch;
	return (uint8_t)(n < 0 ? 0 : n > 127 ? 127 : n);
}
uint32_t cc_theory_chord(uint8_t root_note, cc_chord_quality_t quality, const uint8_t *prev, uint32_t prev_count,
	uint8_t *out, uint32_t max)
{
	(void)quality;
	(void)prev;
	(void)prev_count;
	if (!max)
		return 0;
	out[0] = root_note;
	return 1;
}
const char *cc_chord_name(cc_chord_quality_t q)
{
	(void)q;
	return "";
}
bool cc_theory_step_gate(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar, float energy,
	uint8_t *velocity, uint8_t *ratchet)
{
	(void)song;
	(void)track;
	(void)step;
	(void)bar;
	(void)energy;
	(void)velocity;
	*ratchet = 0;
	return true;
}
void cc_theory_generate_song(cc_song_t *song)
{
	(void)song;
}
void cc_theory_generate_pattern(cc_song_t *song, uint32_t slot)
{
	(void)song;
	(void)slot;
}
void cc_theory_reroll(cc_song_t *song, uint64_t entropy)
{
	if (!song->seed_locked)
		song->seed = cc_hash64(song->seed, entropy);
}
void cc_theory_apply_genre(cc_song_t *song, cc_genre_t genre)
{
	song->genre = (uint8_t)genre;
}
bool cc_theory_init(void)
{
	return true;
}
