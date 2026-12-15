/******************************************************************************
* File: x3_camf_test.c
*
* Test for the CAMF decoder (x3fsak.c) and parser (x3_camf.c).
*
*   x3_camf_test FILE.X3F [DUMP.txt] [DECODED.dat]
*
* 1. Decodes only the CAMF section of FILE.X3F (extract_x3_camf_buf).
* 2. Writes every record in a canonical text form to DUMP.txt (default
*    stdout). The form is plain text so the dump of an independent CAMF
*    parser can be diffed against it.
*      REC <i> <tag> 0x<version> off=<offset> size=<size> name=<name>
*      T len=<n> text=<text, \n and \\ escaped>
*      M fmt=<f> elem=<bytes> n=<elements> dims=<size:axis:name|...>
*      D <elements, 16 per line; floats as 8 hex digit bit patterns>
*      P count=<n>
*      p <name>=<value>
*      END count=<records>
* 3. Runs error-case checks and prints PASS / FAIL lines to stderr.
*    Exit code is the number of failures.
******************************************************************************/
#include "x3fsak.h"
#include "x3_camf.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
	if (cond) { fprintf(stderr, "PASS  %s\n", msg); } \
	else      { fprintf(stderr, "FAIL  %s\n", msg); failures++; } \
} while (0)

static void dump_escaped(FILE* out, const char* s, uint32_t len) {
	uint32_t i;
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '\n')      { fputs("\\n", out); }
		else if (c == '\\') { fputs("\\\\", out); }
		else if (c < 32 || c > 126) { fprintf(out, "\\x%02x", c); }
		else                { fputc(c, out); }
	}
}

static void dump_element(FILE* out, const uint8_t* p, uint32_t format) {
	int16_t i16; uint16_t u16; int32_t i32; uint32_t u32;
	switch (format) {
		case CAMF_FMT_INT16:   memcpy(&i16, p, 2); fprintf(out, "%d", i16); break;
		case CAMF_FMT_UINT32:  memcpy(&u32, p, 4); fprintf(out, "%u", u32); break;
		case CAMF_FMT_INT32:   memcpy(&i32, p, 4); fprintf(out, "%d", i32); break;
		case CAMF_FMT_FLOAT32: memcpy(&u32, p, 4); fprintf(out, "%08x", u32); break;
		case CAMF_FMT_UINT8:   fprintf(out, "%u", p[0]); break;
		case CAMF_FMT_UINT16:  memcpy(&u16, p, 2); fprintf(out, "%u", u16); break;
		default:               fprintf(out, "?"); break;
	}
}

/*Canonical dump of every record. Returns the number of records.*/
static int dump_camf(FILE* out, const uint8_t* buf, uint64_t size) {
	int32_t count = camf_count_recs(buf, size);
	uint32_t* offsets = malloc(sizeof(uint32_t) * (count > 0 ? count : 1));
	int32_t i;
	uint32_t j;

	camf_get_indices(buf, size, offsets, (uint32_t)count);
	for (i = 0; i < count; i++) {
		const CAMF_HEADER* rec = camf_rec_at(buf, size, offsets[i]);
		fprintf(out, "REC %d %.4s 0x%08x off=%u size=%u name=%s\n", i, (const char*)rec->camf_tag.array,
				rec->type.num, offsets[i], rec->end_offset.num, camf_rec_name(rec));
		if (rec->camf_tag.num == CMbT) {
			uint32_t len = 0;
			const char* text = camf_cmbt_text(rec, &len);
			fprintf(out, "T len=%u text=", len);
			if (text) { dump_escaped(out, text, len); }
			fprintf(out, "\n");
		} else if (rec->camf_tag.num == CMbM) {
			CAMF_CMBM_INFO info;
			const uint8_t* data = camf_cmbm_data(rec);
			int32_t status = camf_cmbm_info(rec, &info);
			if (status != CAMF_OK) { fprintf(out, "M error=%d\n", status); continue; }
			fprintf(out, "M fmt=%u elem=%u n=%u dims=", info.format, info.elem_size, info.num_elements);
			for (j = 0; j < info.num_dims; j++) {
				fprintf(out, "%s%u:%u:%s", j ? "|" : "", info.dims[j].size, info.dims[j].axis, info.dims[j].name);
			}
			fprintf(out, "\n");
			for (j = 0; j < info.num_elements; j++) {
				fprintf(out, (j % 16 == 0) ? "D " : " ");
				dump_element(out, data + (uint64_t)j * info.elem_size, info.format);
				if (j % 16 == 15 || j + 1 == info.num_elements) { fprintf(out, "\n"); }
			}
		} else if (rec->camf_tag.num == CMbP) {
			int32_t n = camf_cmbp_count(rec);
			fprintf(out, "P count=%d\n", n);
			for (j = 0; (int32_t)j < n; j++) {
				const char *name = "", *value = "";
				camf_cmbp_get(rec, j, &name, &value);
				fprintf(out, "p %s=%s\n", name, value);
			}
		}
	}
	fprintf(out, "END count=%d\n", count);
	free(offsets);
	return count;
}

/*Error handling / bounds checks on a good decoded buffer*/
static void run_checks(uint8_t* buf, uint64_t size) {
	int32_t count = camf_count_recs(buf, size);
	uint32_t* offsets = malloc(sizeof(uint32_t) * count);
	uint8_t* copy;
	CAMF_SEC sec;
	int64_t off, n;
	const CAMF_HEADER *rec, *t_rec, *m_rec, *p_rec;
	CAMF_CMBM_INFO info;
	uint8_t mat_a[64], mat_b[64];
	const char* last_name;
	uint32_t len;
	char msg[256];

	camf_get_indices(buf, size, offsets, (uint32_t)count);
	rec = camf_rec_at(buf, size, offsets[count - 1]);
	CHECK((uint64_t)offsets[count - 1] + rec->end_offset.num == size, "records tile the whole buffer");

	/*Lookups*/
	CHECK(camf_find(buf, size, "NoSuchRecord") == CAMF_ERR_NOT_FOUND, "camf_find: missing name returns -1");
	CHECK(camf_find(buf, size, NULL) == CAMF_ERR_ARG, "camf_find: NULL name returns error");
	last_name = camf_rec_name(rec);
	CHECK(camf_find(buf, size, last_name) == (int64_t)offsets[count - 1], "camf_find: finds the last record");
	camf_find_sec_by_str(buf, size, "NoSuchRecord", &sec);
	CHECK(sec.sec_size.num == 0xFFFFFFFF && sec.camf_hdr == NULL, "legacy find: missing name -> sec_size 0xFFFFFFFF, NULL header");

	/*Legacy matrix copy == new copy*/
	camf_find_sec_by_str(buf, size, "SunlightCCMatrix", &sec);
	memset(mat_a, 0, sizeof(mat_a)); memset(mat_b, 0, sizeof(mat_b));
	camf_cmbm_mat_cpy(&sec, mat_a, sizeof(mat_a));
	n = camf_cmbm_copy(sec.camf_hdr, mat_b, sizeof(mat_b));
	CHECK(n == 36 && memcmp(mat_a, mat_b, sizeof(mat_a)) == 0, "legacy camf_cmbm_mat_cpy matches camf_cmbm_copy (3x3 float)");
	CHECK(camf_cmbm_copy(sec.camf_hdr, mat_b, 8) == 8, "camf_cmbm_copy: honours a short output buffer");

	/*Type checks*/
	t_rec = camf_rec_at(buf, size, (uint32_t)camf_find(buf, size, "CamsettingsInfo"));
	m_rec = camf_rec_at(buf, size, (uint32_t)camf_find(buf, size, "SunlightWBGain"));
	p_rec = camf_rec_at(buf, size, (uint32_t)camf_find(buf, size, "WhiteBalanceGains"));
	CHECK(camf_cmbt_text(t_rec, &len) != NULL && strncmp(camf_cmbt_text(t_rec, NULL), "Camsettings-", 12) == 0, "camf_cmbt_text reads CamsettingsInfo");
	CHECK(camf_cmbt_text(m_rec, &len) == NULL, "camf_cmbt_text: rejects a CMbM");
	CHECK(camf_cmbm_info(t_rec, &info) == CAMF_ERR_WRONG_TYPE, "camf_cmbm_info: rejects a CMbT");
	CHECK(camf_cmbp_count(m_rec) == CAMF_ERR_WRONG_TYPE, "camf_cmbp_count: rejects a CMbM");
	CHECK(camf_cmbp_value(p_rec, "Sunlight") != NULL && strcmp(camf_cmbp_value(p_rec, "Sunlight"), "SunlightWBGain") == 0,
		"camf_cmbp_value(WhiteBalanceGains, Sunlight) == SunlightWBGain");
	CHECK(camf_cmbp_value(p_rec, "Nope") == NULL, "camf_cmbp_value: missing name returns NULL");
	CHECK(camf_cmbp_get(p_rec, 10000, NULL, NULL) == CAMF_ERR_ARG, "camf_cmbp_get: index out of range");

	/*Truncated buffer: the last record no longer fits*/
	n = camf_count_recs(buf, size - 1);
	snprintf(msg, sizeof(msg), "truncated buffer: walk stops before the cut record (%d of %d)", (int)n, count);
	CHECK(n == count - 1, msg);
	CHECK(camf_find(buf, size - 1, last_name) == CAMF_ERR_NOT_FOUND, "truncated buffer: cut record is not found");
	CHECK(camf_rec_at(buf, size, (uint32_t)size) == NULL && camf_rec_at(buf, size, (uint32_t)size - 4) == NULL, "camf_rec_at: offsets at the end are rejected");

	/*Corrupted copies*/
	copy = malloc(size);
	memcpy(copy, buf, size);
	*((uint32_t*)(copy + offsets[5] + 8)) = 0x7FFFFFFF;	/*record 5 size too large*/
	CHECK(camf_count_recs(copy, size) == 5, "corrupt record size: walk stops at the bad record");

	memcpy(copy, buf, size);
	*((uint32_t*)(copy + offsets[5] + 12)) = 0x7FFFFFFF;	/*record 5 name offset outside the record*/
	CHECK(camf_count_recs(copy, size) == 5, "corrupt name offset: record is rejected");

	off = camf_find(buf, size, "SunlightCCMatrix");
	memcpy(copy, buf, size);
	rec = camf_rec_at(copy, size, (uint32_t)off);
	*((uint32_t*)(copy + off + rec->data_offset.num + 4)) = 100;	/*num_dims*/
	CHECK(camf_cmbm_info(rec, &info) == CAMF_ERR_TOO_MANY_DIMS, "corrupt CMbM: too many dims");
	memcpy(copy, buf, size);
	*((uint32_t*)(copy + off + rec->data_offset.num + 12)) = 0x10000000;	/*dim 0 size*/
	CHECK(camf_cmbm_info(rec, &info) == CAMF_ERR_BAD_RECORD, "corrupt CMbM: matrix larger than its record");
	CHECK(camf_cmbm_copy(rec, mat_b, sizeof(mat_b)) == CAMF_ERR_BAD_RECORD, "corrupt CMbM: copy refuses");
	memcpy(copy, buf, size);
	*((uint32_t*)(copy + off + rec->data_offset.num)) = 4;	/*format*/
	CHECK(camf_cmbm_info(rec, &info) == CAMF_ERR_BAD_FORMAT, "corrupt CMbM: unknown format");

	off = camf_find(buf, size, "WhiteBalanceGains");
	memcpy(copy, buf, size);
	rec = camf_rec_at(copy, size, (uint32_t)off);
	*((uint32_t*)(copy + off + rec->data_offset.num)) = 0x01000000;	/*count*/
	CHECK(camf_cmbp_count(rec) == CAMF_ERR_BAD_RECORD, "corrupt CMbP: count larger than its record");

	CHECK(camf_count_recs(NULL, size) == 0 && camf_count_recs(buf, 3) == 0, "NULL / tiny buffer: no records");

	free(copy);
	free(offsets);
}

int main(int argc, char** argv) {
	FILE* fp;
	FILE* out = stdout;
	uint8_t* file_buf;
	long size;
	X3_DIRECTORY dir;
	X3_DIRECTORY_INDEX idx;
	X3_CAMF_DATA camf, small;
	X3_DICT_CAMF* camf_hdr;
	HUFF_LUT lut;
	int status, count;

	if (argc < 2) {
		fprintf(stderr, "usage: %s FILE.X3F [DUMP.txt] [DECODED.dat]\n", argv[0]);
		return 255;
	}
	fp = fopen(argv[1], "rb");
	if (fp == NULL) { fprintf(stderr, "cannot open %s\n", argv[1]); return 255; }
	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	file_buf = malloc(size);
	if (fread(file_buf, 1, size, fp) != (size_t)size) { fprintf(stderr, "short read\n"); return 255; }
	fclose(fp);

	/*Directory checks: a truncated or corrupt directory is refused and left empty*/
	{
		uint32_t dir_off, saved;
		memcpy(&dir_off, file_buf + size - 4, 4);
		CHECK(extract_x3_dictionary_buf(file_buf, 10, &dir) == -1, "directory: rejects a 10 byte buffer");
		CHECK(extract_x3_dictionary_buf(file_buf, (uint64_t)dir_off + 20, &dir) == -1 && dir.num_entries == 0,
			"directory: rejects a file cut inside the directory, and leaves it empty");
		memcpy(&saved, file_buf + dir_off + 8, 4);
		memcpy(file_buf + dir_off + 8, &(uint32_t){MAX_NUM_X3_DIR_ENTRY + 1}, 4);
		CHECK(extract_x3_dictionary_buf(file_buf, (uint64_t)size, &dir) == -1, "directory: rejects more entries than X3_DIRECTORY holds");
		memcpy(file_buf + dir_off + 8, &saved, 4);
		memcpy(&saved, file_buf + dir_off + 12 + 4, 4);		/*size of the first section*/
		memcpy(file_buf + dir_off + 12 + 4, &(uint32_t){(uint32_t)size}, 4);
		CHECK(extract_x3_dictionary_buf(file_buf, (uint64_t)size, &dir) == -1, "directory: rejects a section that runs past the file");
		memcpy(file_buf + dir_off + 12 + 4, &saved, 4);
		CHECK(x3fsak_api_version() == X3FSAK_API_VERSION, "x3fsak_api_version matches the header");
	}
	CHECK(extract_x3_dictionary_buf(file_buf, (uint64_t)size, &dir) == 0, "directory: the file's directory is read");
	get_dir_entry(&dir, &idx);
	CHECK(idx.x3_camf_index != X3_DIR_INDEX_NONE, "directory has a CAMF section");
	camf_hdr = &dir.entries[idx.x3_camf_index].header.x3_camf;
	allocate_x3_camf_data(camf_hdr, &camf);

	/*Decoder argument checks*/
	small.data_size = camf.data_size - 1;
	small.data = camf.data;
	CHECK(extract_x3_camf_buf(file_buf, (uint64_t)size, &dir, &small) == -1, "extract_x3_camf_buf: rejects a too small output buffer");
	CHECK(extract_x3_camf_buf(file_buf, (uint64_t)dir.entries[idx.x3_camf_index].offset + 100, &dir, &camf) == -1,
		"extract_x3_camf_buf: rejects a section that does not fit the file");
	/*Huffman table checks: a corrupt table is refused instead of being expanded past the LUT*/
	{
		uint8_t bad[X3_HUF_ENTRIES(camf_hdr->x3_camf_v5.huf_table)][2];
		memcpy(bad, camf_hdr->x3_camf_v5.huf_table, sizeof(bad));
		bad[0][0] = 9;
		CHECK(populate_huff_lut_from_table_justified_v3((uint8_t*)bad, X3_HUF_ENTRIES(bad), &lut) == -1,
			"huffman table: rejects a code size above 8");
		memcpy(bad, camf_hdr->x3_camf_v5.huf_table, sizeof(bad));
		bad[0][1] |= 1;		/*a low bit set: the code is not left justified*/
		CHECK(populate_huff_lut_from_table_justified_v2((uint8_t*)bad, X3_HUF_ENTRIES(bad), &lut) == -1,
			"huffman table: rejects a code that is not left justified");
		CHECK(populate_huff_lut_from_table_justified_v3((uint8_t*)bad, 17, &lut) == -1,
			"huffman table: rejects more than 16 entries");
	}
	CHECK(populate_huff_lut_from_table_justified_v3((uint8_t*)camf_hdr->x3_camf_v5.huf_table,
		X3_HUF_ENTRIES(camf_hdr->x3_camf_v5.huf_table), &lut) == 0, "huffman table: the file's CAMF table is accepted");
	CHECK(extract_camf(0, file_buf + dir.entries[idx.x3_camf_index].offset + 0x3C, 1000, &camf, &lut) == -1,
		"extract_camf: stops when the payload runs out");

	/*The real decode*/
	status = extract_x3_camf_buf(file_buf, (uint64_t)size, &dir, &camf);
	CHECK(status == 0, "extract_x3_camf_buf: decodes the CAMF section");
	if (status != 0) { return 255; }

	/*RAW decode bounds checks (each full decode takes ~0.1 s)*/
	if (idx.x3_imag_index != X3_DIR_INDEX_NONE) {
		X3_RAW_DATA raw;
		X3_CAMF_DATA raw_camf;
		X3_DIR_ENTRY* imag = &dir.entries[idx.x3_imag_index];
		uint32_t saved = imag->header.x3_imagQ.data_sizes[2];
		CHECK(allocate_x3_raw_data(&imag->header, &raw, ST_QUATTRO) == 0, "raw: layer buffers allocated");
		allocate_x3_camf_data(camf_hdr, &raw_camf);
		CHECK(extract_x3_raw_buf_mt(file_buf, (uint64_t)size, &dir, &raw, &raw_camf, X3_THREADS_1) == 0, "raw: the file decodes");
		CHECK(extract_x3_raw_buf_mt(file_buf, (uint64_t)imag->offset + imag->size / 2, &dir, &raw, &raw_camf, X3_THREADS_1) == -1,
			"raw: rejects a file cut inside the RAW section");
		imag->header.x3_imagQ.data_sizes[2] = saved / 2;
		CHECK(extract_x3_raw_buf_mt(file_buf, (uint64_t)size, &dir, &raw, &raw_camf, X3_THREADS_2) == -1,
			"raw: a layer that needs more than its coded bytes is an error");
		imag->header.x3_imagQ.data_sizes[2] = saved;
		imag->header.x3_imagQ.data_sizes[0] = imag->size;
		CHECK(extract_x3_raw_buf_mt(file_buf, (uint64_t)size, &dir, &raw, &raw_camf, X3_THREADS_4) == -1,
			"raw: rejects a layer size larger than the RAW section");
		get_dir_entry(&dir, &idx);	/*restore the header from the file*/
		CHECK(extract_x3_dictionary_buf(file_buf, (uint64_t)size, &dir) == 0, "directory: read again");
		deallocate_x3_raw_data(raw);
		deallocate_x3_camf_data(&raw_camf);
	}
	if (argc > 3) {
		FILE* dfp = fopen(argv[3], "wb");
		fwrite(camf.data, 1, camf.data_size, dfp);
		fclose(dfp);
	}

	if (argc > 2) {
		out = fopen(argv[2], "wb");	/*binary: keep \n line endings on Windows*/
		if (out == NULL) { fprintf(stderr, "cannot write %s\n", argv[2]); return 255; }
	}
	count = dump_camf(out, camf.data, camf.data_size);
	if (out != stdout) { fclose(out); }
	fprintf(stderr, "INFO  %d records, %u decoded bytes\n", count, camf.data_size);

	run_checks(camf.data, camf.data_size);

	deallocate_x3_camf_data(&camf);
	free(file_buf);
	fprintf(stderr, "%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
	return failures;
}
