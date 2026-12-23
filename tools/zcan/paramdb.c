#include "paramdb.h"
#include "vendor/cJSON.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static char *dupstr(const char *s)
{
	return s ? strdup(s) : NULL;
}

static double num(const cJSON *o, const char *key, double dflt)
{
	const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);

	return cJSON_IsNumber(v) ? v->valuedouble : dflt;
}

/* "0=Off, 1=Run, 2=Precharge" -> enums. Labels may contain spaces; entries are separated by commas. */
static void parse_enums(struct oi_param *p)
{
	const char *s = p->unit;
	int cap = 0, pow2 = 1;

	if (!s || (!isdigit((unsigned char)*s) && *s != '-'))
		return;
	while (*s) {
		char *end;
		long v = strtol(s, &end, 10);
		const char *lab, *stop;

		if (end == s || *end != '=')
			goto bad;
		lab = end + 1;
		stop = strchr(lab, ',');
		if (!stop)
			stop = lab + strlen(lab);
		if (p->nenums == cap)
			p->enums = realloc(p->enums, (cap = cap ? cap * 2 : 8) * sizeof(*p->enums));
		while (lab < stop && *lab == ' ')
			lab++;
		p->enums[p->nenums].value = (int)v;
		p->enums[p->nenums].label = strndup(lab, stop - lab);
		for (char *e = p->enums[p->nenums].label + strlen(p->enums[p->nenums].label); e > p->enums[p->nenums].label && e[-1] == ' ';)
			*--e = 0;
		if (v <= 0 || (v & (v - 1)))
			pow2 = 0;
		p->nenums++;
		s = *stop ? stop + 1 : stop;
		while (*s == ' ')
			s++;
	}
	p->bitfield = pow2 && p->nenums > 1 && p->enums[0].value == 1 && p->enums[1].value == 2;
	return;
bad:
	for (int i = 0; i < p->nenums; i++)
		free(p->enums[i].label);
	free(p->enums);
	p->enums = NULL;
	p->nenums = 0;
}

int oi_db_parse(struct oi_db *db, const char *json)
{
	cJSON *root = cJSON_Parse(json), *it;

	memset(db, 0, sizeof(*db));
	if (!cJSON_IsObject(root)) {
		cJSON_Delete(root);
		return -1;
	}
	db->p = calloc(cJSON_GetArraySize(root), sizeof(*db->p));
	cJSON_ArrayForEach(it, root) {
		const cJSON *unit = cJSON_GetObjectItemCaseSensitive(it, "unit");
		const cJSON *cat = cJSON_GetObjectItemCaseSensitive(it, "category");
		const cJSON *isp = cJSON_GetObjectItemCaseSensitive(it, "isparam");
		const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
		struct oi_param *p;

		if (!strcmp(it->string, "serial")) {
			const cJSON *v = cJSON_GetObjectItemCaseSensitive(it, "value");
			db->serial = dupstr(cJSON_IsString(v) ? v->valuestring : NULL);
			continue;
		}
		if (!cJSON_IsNumber(id))
			continue;
		p = &db->p[db->n++];
		p->name = dupstr(it->string);
		p->unit = dupstr(cJSON_IsString(unit) ? unit->valuestring : "");
		p->category = dupstr(cJSON_IsString(cat) ? cat->valuestring : NULL);
		p->id = id->valueint;
		p->isparam = cJSON_IsTrue(isp);
		p->value = num(it, "value", 0);
		p->min = num(it, "minimum", 0);
		p->max = num(it, "maximum", 0);
		p->def = num(it, "default", 0);
		parse_enums(p);
	}
	cJSON_Delete(root);
	return 0;
}

void oi_db_free(struct oi_db *db)
{
	for (int i = 0; i < db->n; i++) {
		struct oi_param *p = &db->p[i];
		for (int j = 0; j < p->nenums; j++)
			free(p->enums[j].label);
		free(p->enums);
		free(p->name);
		free(p->unit);
		free(p->category);
	}
	free(db->p);
	free(db->serial);
	memset(db, 0, sizeof(*db));
}

struct oi_param *oi_db_find(struct oi_db *db, const char *name)
{
	for (int i = 0; i < db->n; i++)
		if (!strcasecmp(db->p[i].name, name))
			return &db->p[i];
	return NULL;
}

struct oi_param *oi_db_find_id(struct oi_db *db, int id)
{
	for (int i = 0; i < db->n; i++)
		if (db->p[i].id == id)
			return &db->p[i];
	return NULL;
}

const char *oi_enum_label(const struct oi_param *p, int value, char *buf, int buflen)
{
	if (!p->nenums)
		return NULL;
	if (p->bitfield) {
		int n = 0;
		buf[0] = 0;
		for (int i = 0; i < p->nenums; i++)
			if (value & p->enums[i].value)
				n += snprintf(buf + n, n < buflen ? buflen - n : 0, "%s%s", n ? "|" : "", p->enums[i].label);
		return n ? buf : (value ? NULL : "none");
	}
	for (int i = 0; i < p->nenums; i++)
		if (p->enums[i].value == value)
			return p->enums[i].label;
	return NULL;
}

int oi_parse_value(const struct oi_param *p, const char *s, double *out)
{
	char *end;
	double v = strtod(s, &end);

	if (end != s && *end == 0) {
		*out = v;
		return 0;
	}
	for (int i = 0; i < p->nenums; i++)
		if (!strcasecmp(p->enums[i].label, s)) {
			*out = p->enums[i].value;
			return 0;
		}
	if (p->bitfield) {	/* "Cruise|Brake" */
		char tmp[256], *tok, *save;
		int acc = 0;
		snprintf(tmp, sizeof(tmp), "%s", s);
		for (tok = strtok_r(tmp, "|+,", &save); tok; tok = strtok_r(NULL, "|+,", &save)) {
			int found = 0;
			for (int i = 0; i < p->nenums; i++)
				if (!strcasecmp(p->enums[i].label, tok)) {
					acc |= p->enums[i].value;
					found = 1;
				}
			if (!found)
				return -1;
		}
		*out = acc;
		return 0;
	}
	return -1;
}

static int mkdirs(const char *path)
{
	char tmp[512];

	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *s = tmp + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(tmp, 0755);
			*s = '/';
		}
	return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

const char *oi_cache_dir(void)
{
	static char dir[512];
	const char *e = getenv("ZCAN_CACHE"), *home = getenv("HOME");

	if (dir[0])
		return dir;
	if (e && *e)
		snprintf(dir, sizeof(dir), "%s", e);
	else if (home && *home && strcmp(home, "/"))
		snprintf(dir, sizeof(dir), "%s/.cache/zcan", home);
	else
		snprintf(dir, sizeof(dir), "/tmp/zcan");
	mkdirs(dir);
	return dir;
}

static void cache_path(char *buf, int len, int node, uint32_t checksum)
{
	snprintf(buf, len, "%s/node%d-%08x.json", oi_cache_dir(), node, checksum);
}

char *oi_cache_read(int node, uint32_t checksum)
{
	char path[600];
	FILE *f;
	long n;
	char *buf;

	cache_path(path, sizeof(path), node, checksum);
	if (!(f = fopen(path, "rb")))
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	rewind(f);
	buf = malloc(n + 1);
	if (fread(buf, 1, n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return NULL;
	}
	buf[n] = 0;
	fclose(f);
	return buf;
}

int oi_cache_write(int node, uint32_t checksum, const char *json, size_t len)
{
	char path[600], tmp[620];
	FILE *f;

	cache_path(path, sizeof(path), node, checksum);
	snprintf(tmp, sizeof(tmp), "%s.part", path);
	if (!(f = fopen(tmp, "wb")))
		return -1;
	if (fwrite(json, 1, len, f) != len) {
		fclose(f);
		return -1;
	}
	fclose(f);
	return rename(tmp, path);
}
