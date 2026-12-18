/******************************************************************************
* File: x3fsak_bench.c
*
* Speed of the decode layouts, and a check that extract_x3_raw_buf_split gives
* exactly the same layers and CAMF as the 1 thread decode.
*
*   x3fsak_bench FILE.X3F [FILE.X3F ...]
*
* For each file: extract_x3_raw_buf_mt with 1, 2 and 4 threads, then
* extract_x3_raw_buf_split with 3, 4, 6, 8, 12, 16, 24 and 32 threads.
* Times are the best of RUNS decodes. Returns 1 if any output differs.
******************************************************************************/
#define _POSIX_C_SOURCE 199309L
#include "x3fsak.h"
#include <time.h>

#ifndef RUNS
#define RUNS 15
#endif
#ifndef SPLIT_LIST
#define SPLIT_LIST {3, 4, 6, 8, 12, 16, 24, 32}
#endif

static double now_ms (void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

typedef struct {
	X3_RAW_DATA raw;
	X3_CAMF_DATA camf;
	size_t sizes[3];
} OUTPUT;

static int alloc_output (X3_DICT_DATA *q, X3_DICT_CAMF *camf_header, OUTPUT *o) {
	int i;
	if (allocate_x3_raw_data(q, &o->raw, ST_QUATTRO) != 0) {
		return -1;
	}
	for (i = 0; i < 3; i++) {
		o->sizes[i] = (size_t)o->raw.layers[i].dim[0] * o->raw.layers[i].dim[1] * sizeof(uint16_t);
		memset(o->raw.layers[i].data, 0xAB, o->sizes[i]);	/*so a pixel that isn't written shows up*/
	}
	allocate_x3_camf_data(camf_header, &o->camf);
	return o->camf.data == NULL ? -1 : 0;
}

static int same (OUTPUT *a, OUTPUT *b) {
	int i;
	for (i = 0; i < 3; i++) {
		if (memcmp(a->raw.layers[i].data, b->raw.layers[i].data, a->sizes[i]) != 0) {
			return 0;
		}
	}
	return memcmp(a->camf.data, b->camf.data, a->camf.data_size) == 0;
}

int main (int argc, char** argv) {
	static const int split_threads[] = SPLIT_LIST;
	static const int mt_threads[] = {1, 2, 4};
	int f, t, r, bad = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: x3fsak_bench FILE.X3F [FILE.X3F ...]\n");
		return 2;
	}
	for (f = 1; f < argc; f++) {
		FILE *fp = fopen(argv[f], "rb");
		uint8_t *buf;
		long size;
		X3_DIRECTORY dir;
		X3_DIRECTORY_INDEX idx;
		OUTPUT ref, out;
		if (fp == NULL) {
			fprintf(stderr, "cannot open %s\n", argv[f]);
			return 2;
		}
		fseek(fp, 0, SEEK_END);
		size = ftell(fp);
		fseek(fp, 0, SEEK_SET);
		buf = malloc((size_t)size);
		if (buf == NULL || fread(buf, 1, (size_t)size, fp) != (size_t)size) {
			fprintf(stderr, "cannot read %s\n", argv[f]);
			return 2;
		}
		fclose(fp);
		if (extract_x3_dictionary_buf(buf, (uint64_t)size, &dir) != 0) {
			fprintf(stderr, "%s: not a readable X3F\n", argv[f]);
			return 2;
		}
		get_dir_entry(&dir, &idx);
		if (idx.x3_imag_index == X3_DIR_INDEX_NONE || idx.x3_camf_index == X3_DIR_INDEX_NONE ||
				alloc_output(&dir.entries[idx.x3_imag_index].header, &dir.entries[idx.x3_camf_index].header.x3_camf, &ref) != 0 ||
				alloc_output(&dir.entries[idx.x3_imag_index].header, &dir.entries[idx.x3_camf_index].header.x3_camf, &out) != 0) {
			fprintf(stderr, "%s: no Quattro RAW / CAMF, or out of memory\n", argv[f]);
			return 2;
		}
		printf("%s  (%u x %u top layer)\n", argv[f], (unsigned)ref.raw.layers[2].dim[0], (unsigned)ref.raw.layers[2].dim[1]);
		if (extract_x3_raw_buf_mt(buf, (uint64_t)size, &dir, &ref.raw, &ref.camf, X3_THREADS_1) != 0) {
			fprintf(stderr, "%s: decode failed\n", argv[f]);
			return 2;
		}
		for (t = 0; t < (int)(sizeof(mt_threads) / sizeof(mt_threads[0])) + (int)(sizeof(split_threads) / sizeof(split_threads[0])); t++) {
			int is_split = t >= (int)(sizeof(mt_threads) / sizeof(mt_threads[0]));
			int n = is_split ? split_threads[t - (int)(sizeof(mt_threads) / sizeof(mt_threads[0]))] : mt_threads[t];
			double best = 1e30;
			int status = 0, ok;
			for (r = 0; r < RUNS; r++) {
				double t0;
				int i;
				for (i = 0; i < 3; i++) {
					memset(out.raw.layers[i].data, 0xAB, out.sizes[i]);
				}
				t0 = now_ms();
				status |= is_split ? extract_x3_raw_buf_split(buf, (uint64_t)size, &dir, &out.raw, &out.camf, n)
				                   : extract_x3_raw_buf_mt(buf, (uint64_t)size, &dir, &out.raw, &out.camf, n);
				t0 = now_ms() - t0;
				if (t0 < best) {
					best = t0;
				}
			}
			ok = status == 0 && same(&ref, &out);
			bad |= !ok;
			printf("  %-6s %2d threads  %6.1f ms  %s\n", is_split ? "split" : "mt", n, best, ok ? "identical" : "DIFFERENT");
		}
		deallocate_x3_raw_data(ref.raw);
		deallocate_x3_raw_data(out.raw);
		deallocate_x3_camf_data(&ref.camf);
		deallocate_x3_camf_data(&out.camf);
		free(buf);
	}
	return bad;
}
