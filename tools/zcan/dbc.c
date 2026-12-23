#include "dbc.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/can.h>

static char *skipws(char *s)
{
	while (*s && isspace((unsigned char)*s))
		s++;
	return s;
}

static char *word(char **s)	/* next identifier/number token */
{
	char *p = skipws(*s), *start = p;

	while (*p && !isspace((unsigned char)*p) && *p != ':' && *p != '|' && *p != '@' && *p != '(' &&
	       *p != ',' && *p != ')' && *p != '[' && *p != ';' && *p != '"')
		p++;
	*s = p;
	return p > start ? strndup(start, p - start) : NULL;
}

static char *quoted(char **s)
{
	char *p = strchr(*s, '"'), *e;

	if (!p || !(e = strchr(p + 1, '"')))
		return NULL;
	*s = e + 1;
	return strndup(p + 1, e - p - 1);
}

static uint32_t file_id(unsigned long v)
{
	return (v & 0x80000000UL) ? ((uint32_t)(v & CAN_EFF_MASK) | CAN_EFF_FLAG) : (uint32_t)v;
}

static struct dbc_msg *find_file_id(struct dbc *db, uint32_t id, int from)
{
	for (int i = from; i < db->n; i++)
		if (db->msgs[i].id == id)
			return &db->msgs[i];
	return NULL;
}

int dbc_load(struct dbc *db, const char *path)
{
	FILE *f = fopen(path, "r");
	char line[4096];
	struct dbc_msg *cur = NULL;
	int first = db->n, cap = db->n;
	const char *src;

	if (!f) {
		perror(path);
		return -1;
	}
	src = strdup(path);
	while (fgets(line, sizeof(line), f)) {
		char *s = skipws(line);

		if (!strncmp(s, "BO_ ", 4)) {
			char *name;
			unsigned long id;
			s += 4;
			id = strtoul(s, &s, 10);
			name = word(&s);
			s = strchr(s, ':');
			if (!name || !s) {
				free(name);
				cur = NULL;
				continue;
			}
			if (db->n == cap || !db->msgs)
				db->msgs = realloc(db->msgs, (cap = db->n * 2 + 16) * sizeof(*db->msgs));
			cur = &db->msgs[db->n++];
			memset(cur, 0, sizeof(*cur));
			cur->id = file_id(id);
			cur->name = name;
			cur->dlc = strtol(s + 1, NULL, 10);
			cur->source = src;
			if (id == 0xC0000000UL)	/* VECTOR__INDEPENDENT_SIG_MSG: not a real frame */
				cur->id = 0xffffffff;
		} else if (!strncmp(s, "SG_ ", 4) && cur) {
			struct dbc_sig sg = { 0 };
			char *mux;
			s += 4;
			sg.name = word(&s);
			s = skipws(s);
			if (*s != ':') {	/* multiplexer indicator such as M or m3 */
				mux = word(&s);
				free(mux);
				s = skipws(s);
			}
			if (*s != ':' || !sg.name) {
				free(sg.name);
				continue;
			}
			s++;
			sg.start = strtol(s, &s, 10);
			if (*s++ != '|')
				goto badsig;
			sg.len = strtol(s, &s, 10);
			if (*s++ != '@')
				goto badsig;
			sg.little_endian = *s++ == '1';
			sg.is_signed = *s++ == '-';
			s = strchr(s, '(');
			if (!s)
				goto badsig;
			sg.factor = strtod(s + 1, &s);
			if (*s == ',')
				s++;
			sg.offset = strtod(s, &s);
			sg.unit = quoted(&s);
			cur->sigs = realloc(cur->sigs, (cur->nsigs + 1) * sizeof(sg));
			cur->sigs[cur->nsigs++] = sg;
			continue;
badsig:
			free(sg.name);
		} else if (!strncmp(s, "VAL_ ", 5)) {
			unsigned long id;
			char *signame;
			struct dbc_msg *m;
			struct dbc_sig *sg = NULL;
			s += 5;
			id = strtoul(s, &s, 10);
			signame = word(&s);
			m = signame ? find_file_id(db, file_id(id), first) : NULL;
			for (int i = 0; m && i < m->nsigs; i++)
				if (!strcmp(m->sigs[i].name, signame))
					sg = &m->sigs[i];
			free(signame);
			while (sg) {
				char *end;
				long long v;
				char *lab;
				s = skipws(s);
				v = strtoll(s, &end, 10);
				if (end == s)
					break;
				s = end;
				if (!(lab = quoted(&s)))
					break;
				sg->vals = realloc(sg->vals, (sg->nvals + 1) * sizeof(*sg->vals));
				sg->vals[sg->nvals].value = v;
				sg->vals[sg->nvals++].label = lab;
			}
		}
	}
	fclose(f);
	return db->n - first;
}

void dbc_free(struct dbc *db)
{
	for (int i = 0; i < db->n; i++) {
		struct dbc_msg *m = &db->msgs[i];
		for (int j = 0; j < m->nsigs; j++) {
			for (int k = 0; k < m->sigs[j].nvals; k++)
				free(m->sigs[j].vals[k].label);
			free(m->sigs[j].vals);
			free(m->sigs[j].name);
			free(m->sigs[j].unit);
		}
		free(m->sigs);
		free(m->name);
	}
	free(db->msgs);
	db->msgs = NULL;
	db->n = 0;
}

struct dbc_msg *dbc_find(struct dbc *db, uint32_t can_id)
{
	uint32_t id = (can_id & CAN_EFF_FLAG) ? (can_id & (CAN_EFF_MASK | CAN_EFF_FLAG)) : (can_id & CAN_SFF_MASK);

	for (int i = 0; i < db->n; i++)
		if (db->msgs[i].id == id)
			return &db->msgs[i];
	return NULL;
}

static int bit(const uint8_t *d, int n)
{
	return n >= 0 && n < 64 ? (d[n / 8] >> (n % 8)) & 1 : 0;
}

int64_t dbc_raw(const struct dbc_sig *s, const uint8_t *d)
{
	uint64_t v = 0;

	if (s->len <= 0 || s->len > 64)
		return 0;
	if (s->little_endian) {
		for (int i = s->len - 1; i >= 0; i--)
			v = (v << 1) | bit(d, s->start + i);
	} else {	/* Motorola: start is the MSB in DBC "sawtooth" bit numbering */
		int pos = s->start;
		for (int i = 0; i < s->len; i++) {
			v = (v << 1) | bit(d, pos);
			pos = (pos % 8 == 0) ? pos + 15 : pos - 1;
		}
	}
	if (s->is_signed && s->len < 64 && (v >> (s->len - 1)) & 1)
		v |= ~0ULL << s->len;
	return (int64_t)v;
}

double dbc_value(const struct dbc_sig *s, const uint8_t *d)
{
	return dbc_raw(s, d) * s->factor + s->offset;
}

const char *dbc_label(const struct dbc_sig *s, int64_t raw)
{
	for (int i = 0; i < s->nvals; i++)
		if (s->vals[i].value == raw)
			return s->vals[i].label;
	return NULL;
}
