#include "oiclient.h"
#include "sdo.h"

#include <stdio.h>
#include <stdlib.h>

static void sdo_err(char *err, int errlen, const char *what, int r, uint32_t ab, int node)
{
	if (r == SDO_TIMEOUT)
		snprintf(err, errlen, "%s: no reply from node %d", what, node);
	else if (r == SDO_ABORTED)
		snprintf(err, errlen, "%s: %s (0x%08x)", what, sdo_abort_str(ab), ab);
	else
		snprintf(err, errlen, "%s: protocol error", what);
}

int oi_load_db(int fd, int node, int force, struct oi_db *db, char **json_out, void (*progress)(size_t bytes),
	       int *downloaded, char *err, int errlen)
{
	uint32_t sum, ab = 0;
	char *json = NULL;
	size_t len = 0;
	int r;

	if (downloaded)
		*downloaded = 0;
	if ((r = sdo_read(fd, node, SDO_IDX_SERIAL, 3, &sum, &ab, 500))) {
		sdo_err(err, errlen, "read checksum", r, ab, node);
		return -1;
	}
	if (!force)
		json = oi_cache_read(node, sum);
	if (!json) {
		/* The device streams the JSON from its main loop; if a transfer ends early the JSON will not parse. */
		for (int tries = 0; tries < 3 && !json; tries++) {
			r = sdo_upload(fd, node, SDO_IDX_STRINGS, 0, &json, &len, 1000, progress);
			if (r == SDO_OK) {
				struct oi_db probe;
				if (oi_db_parse(&probe, json) == 0 && probe.n > 0) {
					oi_db_free(&probe);
					break;
				}
				oi_db_free(&probe);
				free(json);
				json = NULL;
				r = SDO_PROTO;
			}
		}
		if (!json) {
			sdo_err(err, errlen, "download parameter database", r, 0, node);
			return -1;
		}
		oi_cache_write(node, sum, json, len);
		if (downloaded)
			*downloaded = 1;
	}
	if (oi_db_parse(db, json) < 0 || db->n == 0) {
		snprintf(err, errlen, "parameter database is not valid JSON");
		free(json);
		return -1;
	}
	if (json_out)
		*json_out = json;
	else
		free(json);
	return 0;
}
