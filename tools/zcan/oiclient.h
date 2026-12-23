/* openinverter client: load a device's parameter database (cache by checksum, else download over SDO). */
#ifndef ZCAN_OICLIENT_H
#define ZCAN_OICLIENT_H

#include <stddef.h>
#include "paramdb.h"

/* fd: CAN socket receiving 0x580+node. force: ignore the cache. json_out (optional): the raw JSON (malloc'd).
 * progress (optional): bytes downloaded so far. err: message on failure. Returns 0 or -1.
 * *downloaded is set to 1 if the database came over the bus (not the cache). */
int oi_load_db(int fd, int node, int force, struct oi_db *db, char **json_out, void (*progress)(size_t bytes),
	       int *downloaded, char *err, int errlen);

#endif
