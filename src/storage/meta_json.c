#include "meta_json.h"

#include <stdio.h>
#include <string.h>

typedef struct {
	const char *s;
	size_t len, pos;
} js_t;

static void ws(js_t *j)
{
	while (j->pos < j->len && (j->s[j->pos] == ' ' || j->s[j->pos] == '\t' || j->s[j->pos] == '\n' ||
							   j->s[j->pos] == '\r'))
		j->pos++;
}

static int hexv(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

// Parses a string at pos (on the opening quote) into out (may be NULL to skip).
static bool str(js_t *j, char *out, size_t cap)
{
	if (j->pos >= j->len || j->s[j->pos] != '"')
		return false;
	j->pos++;
	size_t n = 0;
	while (j->pos < j->len) {
		char c = j->s[j->pos++];
		if (c == '"') {
			if (out && cap)
				out[n < cap ? n : cap - 1] = 0;
			return true;
		}
		if ((unsigned char)c < 0x20)
			return false;
		if (c == '\\') {
			if (j->pos >= j->len)
				return false;
			const char e = j->s[j->pos++];
			switch (e) {
			case '"': case '\\': case '/':
				c = e;
				break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'u': {
				if (j->pos + 4 > j->len)
					return false;
				int v = 0;
				for (int k = 0; k < 4; k++) {
					const int h = hexv(j->s[j->pos + (size_t)k]);
					if (h < 0)
						return false;
					v = v * 16 + h;
				}
				j->pos += 4;
				c = (v >= 0x20 && v < 0x7F) ? (char)v : '?';
				break;
			}
			default:
				return false;
			}
		}
		if (out && n + 1 < cap)
			out[n++] = c;
	}
	return false;
}

static bool number(js_t *j, double *out)
{
	const size_t start = j->pos;
	if (j->pos < j->len && j->s[j->pos] == '-')
		j->pos++;
	bool digits = false;
	double v = 0.0, scale = 1.0;
	bool frac = false;
	while (j->pos < j->len) {
		const char c = j->s[j->pos];
		if (c >= '0' && c <= '9') {
			digits = true;
			if (frac) {
				scale *= 0.1;
				v += (c - '0') * scale;
			} else {
				v = v * 10.0 + (c - '0');
			}
		} else if (c == '.' && !frac) {
			frac = true;
		} else if (c == 'e' || c == 'E' || c == '+' || (c == '-' && j->pos > start)) {
			// Exponents are legal JSON but meaningless for our fields: accept and ignore.
		} else {
			break;
		}
		j->pos++;
	}
	if (!digits)
		return false;
	if (out)
		*out = j->s[start] == '-' ? -v : v;
	return true;
}

static bool literal(js_t *j, const char *word)
{
	const size_t n = strlen(word);
	if (j->pos + n > j->len || memcmp(j->s + j->pos, word, n) != 0)
		return false;
	j->pos += n;
	return true;
}

// Skips any value, iteratively for containers (bounded depth, no recursion).
static bool skip_value(js_t *j)
{
	char stack[32];
	int depth = 0;
	for (;;) {
		ws(j);
		if (j->pos >= j->len)
			return false;
		const char c = j->s[j->pos];
		if (c == '{' || c == '[') {
			if (depth >= (int)sizeof stack)
				return false;
			stack[depth++] = c == '{' ? '}' : ']';
			j->pos++;
			ws(j);
			if (j->pos < j->len && j->s[j->pos] == stack[depth - 1]) {
				j->pos++;
				depth--;
				goto after_value;
			}
			if (stack[depth - 1] == '}') {
				if (!str(j, NULL, 0))
					return false;
				ws(j);
				if (j->pos >= j->len || j->s[j->pos] != ':')
					return false;
				j->pos++;
			}
			continue;
		}
		if (c == '"') {
			if (!str(j, NULL, 0))
				return false;
		} else if (c == 't') {
			if (!literal(j, "true"))
				return false;
		} else if (c == 'f') {
			if (!literal(j, "false"))
				return false;
		} else if (c == 'n') {
			if (!literal(j, "null"))
				return false;
		} else if (!number(j, NULL)) {
			return false;
		}
	after_value:
		for (;;) {
			if (depth == 0)
				return true;
			ws(j);
			if (j->pos >= j->len)
				return false;
			const char d = j->s[j->pos];
			if (d == ',') {
				j->pos++;
				ws(j);
				if (stack[depth - 1] == '}') {
					if (!str(j, NULL, 0))
						return false;
					ws(j);
					if (j->pos >= j->len || j->s[j->pos] != ':')
						return false;
					j->pos++;
				}
				break; // next value
			}
			if (d == stack[depth - 1]) {
				j->pos++;
				depth--;
				continue;
			}
			return false;
		}
	}
}

bool cc_meta_parse(const char *json, size_t len, cc_meta_t *out)
{
	memset(out, 0, sizeof *out);
	if (!json || len > CC_META_JSON_MAX)
		return false;
	js_t j = { json, len, 0 };
	// UTF-8 BOM.
	if (len >= 3 && (unsigned char)json[0] == 0xEF && (unsigned char)json[1] == 0xBB && (unsigned char)json[2] == 0xBF)
		j.pos = 3;
	ws(&j);
	if (j.pos >= j.len || json[j.pos] != '{')
		return false;
	j.pos++;
	ws(&j);
	if (j.pos < j.len && json[j.pos] == '}')
		return true;
	for (;;) {
		char key[24];
		ws(&j);
		if (!str(&j, key, sizeof key))
			return false;
		ws(&j);
		if (j.pos >= j.len || json[j.pos] != ':')
			return false;
		j.pos++;
		ws(&j);
		if (j.pos >= j.len)
			return false;
		struct {
			const char *k;
			char *dst;
			size_t cap;
			bool *flag;
		} strings[] = {
			{ "title", out->title, sizeof out->title, &out->has_title },
			{ "artist", out->artist, sizeof out->artist, &out->has_artist },
			{ "kind", out->kind, sizeof out->kind, &out->has_kind },
			{ "notes", out->notes, sizeof out->notes, &out->has_notes },
			{ "cover", out->cover, sizeof out->cover, &out->has_cover },
		};
		bool taken = false;
		for (size_t i = 0; i < sizeof strings / sizeof strings[0]; i++)
			if (!strcmp(key, strings[i].k) && json[j.pos] == '"') {
				if (!str(&j, strings[i].dst, strings[i].cap))
					return false;
				*strings[i].flag = true;
				taken = true;
			}
		if (!taken && !strcmp(key, "year") && json[j.pos] != '"' && json[j.pos] != '{' && json[j.pos] != '[') {
			double v = 0;
			if (number(&j, &v)) {
				if (v >= 1950 && v <= 2100) {
					out->year = (uint32_t)v;
					out->has_year = true;
				}
				taken = true;
			}
		}
		if (!taken && !strcmp(key, "title_id") && json[j.pos] == '"') {
			char hex[16];
			if (!str(&j, hex, sizeof hex))
				return false;
			uint32_t v = 0;
			size_t k = 0;
			for (; hex[k]; k++) {
				const int h = hexv(hex[k]);
				if (h < 0 || k >= 8)
					break;
				v = v << 4 | (uint32_t)h;
			}
			if (k == 8 && !hex[k]) {
				out->title_id = v;
				out->has_title_id = true;
			}
			taken = true;
		}
		if (!taken && !skip_value(&j))
			return false;
		ws(&j);
		if (j.pos >= j.len)
			return false;
		if (json[j.pos] == ',') {
			j.pos++;
			continue;
		}
		if (json[j.pos] == '}')
			return true;
		return false;
	}
}

static size_t put_str(char *out, size_t cap, size_t n, const char *s)
{
	if (n + 1 >= cap)
		return cap;
	out[n++] = '"';
	for (; *s; s++) {
		char esc = 0;
		switch (*s) {
		case '"': esc = '"'; break;
		case '\\': esc = '\\'; break;
		case '\n': esc = 'n'; break;
		case '\r': esc = 'r'; break;
		case '\t': esc = 't'; break;
		default:
			break;
		}
		if (esc) {
			if (n + 2 >= cap)
				return cap;
			out[n++] = '\\';
			out[n++] = esc;
		} else if ((unsigned char)*s < 0x20) {
			if (n + 6 >= cap)
				return cap;
			n += (size_t)snprintf(out + n, cap - n, "\\u%04x", (unsigned)(unsigned char)*s);
		} else {
			if (n + 1 >= cap)
				return cap;
			out[n++] = *s;
		}
	}
	if (n + 1 >= cap)
		return cap;
	out[n++] = '"';
	return n;
}

size_t cc_meta_write(const cc_meta_t *m, char *out, size_t cap)
{
	size_t n = 0;
	bool first = true;
#define CC_META_KEY(name)                                                                 \
	do {                                                                                 \
		const int w = snprintf(out + n, cap > n ? cap - n : 0, "%s\n  \"%s\": ", first ? "{" : ",", name); \
		if (w < 0 || n + (size_t)w >= cap)                                               \
			return 0;                                                                    \
		n += (size_t)w;                                                                  \
		first = false;                                                                   \
	} while (0)
	const struct {
		const char *k;
		const char *v;
		bool set;
	} strings[] = {
		{ "title", m->title, m->has_title },
		{ "artist", m->artist, m->has_artist },
		{ "kind", m->kind, m->has_kind },
		{ "notes", m->notes, m->has_notes },
		{ "cover", m->cover, m->has_cover },
	};
	for (size_t i = 0; i < sizeof strings / sizeof strings[0]; i++) {
		if (!strings[i].set)
			continue;
		CC_META_KEY(strings[i].k);
		n = put_str(out, cap, n, strings[i].v);
		if (n >= cap)
			return 0;
	}
	if (m->has_year) {
		CC_META_KEY("year");
		const int w = snprintf(out + n, cap - n, "%u", (unsigned)m->year);
		if (w < 0 || n + (size_t)w >= cap)
			return 0;
		n += (size_t)w;
	}
	if (m->has_title_id) {
		CC_META_KEY("title_id");
		const int w = snprintf(out + n, cap - n, "\"%08X\"", (unsigned)m->title_id);
		if (w < 0 || n + (size_t)w >= cap)
			return 0;
		n += (size_t)w;
	}
#undef CC_META_KEY
	const int w = snprintf(out + n, cap - n, first ? "{}\n" : "\n}\n");
	if (w < 0 || n + (size_t)w >= cap)
		return 0;
	return n + (size_t)w;
}
