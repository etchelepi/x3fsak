/******************************************************************************
* File: x3_camf.c
*
* purpose: 	Parsing of the DECODED CAMF metadata buffer (see x3_camf.h for the
*           record layout). Decoding the CAMF section from the X3F file is in
*           x3fsak.c.
*
*           Every accessor validates offsets against the record it reads, and
*           records are validated against the buffer when they are located, so
*           bad data gives an error code instead of an out of bounds read.
*           Nothing in here prints; callers decide what to report.
*
* Engineer: Evan Tchelepi
*
* Table Of Contents:
*		Helpers
*		Record walking
*		CMbT / CMbM / CMbP accessors
*		Legacy API
*
******************************************************************************/
#include "x3_camf.h"

#define CAMF_REC_HDR_SIZE 20	/*tag, version, size, name offset, value offset*/

/*Bytes per element for each CMbM format. 4 and 7 have not been seen.*/
static const uint8_t cmbm_lut[8] = {	2, /*0: int16*/
										4, /*1: uint32*/
										4, /*2: int32*/
										4, /*3: float32*/
										0, /*4: unknown*/
										1, /*5: uint8*/
										2, /*6: uint16*/
										0};/*7: unknown*/

/******************************************************************************
*******************************************************************************
* Helpers
*******************************************************************************
******************************************************************************/

/*Alignment safe little endian read*/
static uint32_t rd32(const uint8_t* p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
	return v;
}

static uint32_t rec_size(const CAMF_HEADER* rec) {
	return rd32((const uint8_t*)rec + 8);
}

/*Return the NUL terminated string at `off` inside the record, or NULL if the
offset is outside the record or the string is not terminated inside it.*/
static const char* rec_str(const CAMF_HEADER* rec, uint64_t off) {
	const uint8_t* base = (const uint8_t*)rec;
	uint32_t size = rec_size(rec);
	if (off >= size) {
		return NULL;
	}
	if (memchr(base + off, 0, size - off) == NULL) {
		return NULL;
	}
	return (const char*)(base + off);
}

uint32_t camf_fmt_size(uint32_t format) {
	return (format < sizeof(cmbm_lut)) ? cmbm_lut[format] : 0;
}

/******************************************************************************
*******************************************************************************
* Record walking
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name: camf_rec_at
*
* Return the record at `offset` if it is a valid CMb* record that fits in the
* buffer and whose name / value offsets are inside it. NULL otherwise.
******************************************************************************/
CAMF_HEADER* camf_rec_at(const uint8_t* buffer, uint64_t buffer_size, uint32_t offset) {
	const uint8_t* p;
	uint32_t size, name_off, value_off;

	if (buffer == NULL || offset > buffer_size || buffer_size - offset < CAMF_REC_HDR_SIZE) {
		return NULL;
	}
	p = buffer + offset;
	if ((rd32(p) & MASK) != CMb) {
		return NULL;
	}
	size      = rd32(p + 8);
	name_off  = rd32(p + 12);
	value_off = rd32(p + 16);
	if (size < CAMF_REC_HDR_SIZE || size > buffer_size - offset) {
		return NULL;
	}
	if (name_off < CAMF_REC_HDR_SIZE || name_off >= size || value_off < CAMF_REC_HDR_SIZE || value_off >= size) {
		return NULL;
	}
	if (memchr(p + name_off, 0, size - name_off) == NULL) {
		return NULL;
	}
	return (CAMF_HEADER*)p;
}

/******************************************************************************
* Function Name: camf_next_rec
*
* Offset of the record after the one at `offset`, or -1 at the end of the
* buffer (or if the next record is not valid).
******************************************************************************/
int64_t camf_next_rec(const uint8_t* buffer, uint64_t buffer_size, uint32_t offset) {
	const CAMF_HEADER* rec = camf_rec_at(buffer, buffer_size, offset);
	uint64_t next;
	if (rec == NULL) {
		return CAMF_ERR_NOT_FOUND;
	}
	next = (uint64_t)offset + rec_size(rec);
	if (next > UINT32_MAX || camf_rec_at(buffer, buffer_size, (uint32_t)next) == NULL) {
		return CAMF_ERR_NOT_FOUND;
	}
	return (int64_t)next;
}

/******************************************************************************
* Function Name: camf_get_indices
*
* Walk every record from the start of the buffer. Stores up to max_offsets
* record offsets in `offsets` (which may be NULL to just count) and returns
* the total number of records found.
******************************************************************************/
int32_t camf_get_indices(const uint8_t* buffer, uint64_t buffer_size, uint32_t* offsets, uint32_t max_offsets) {
	int32_t count = 0;
	int64_t offset = 0;

	if (camf_rec_at(buffer, buffer_size, 0) == NULL) {
		return 0;
	}
	while (offset >= 0) {
		if (offsets != NULL && (uint32_t)count < max_offsets) {
			offsets[count] = (uint32_t)offset;
		}
		count++;
		offset = camf_next_rec(buffer, buffer_size, (uint32_t)offset);
	}
	return count;
}

int32_t camf_count_recs(const uint8_t* buffer, uint64_t buffer_size) {
	return camf_get_indices(buffer, buffer_size, NULL, 0);
}

/******************************************************************************
* Function Name: camf_find
*
* Offset of the first record named `name`, or -1 if there is none.
******************************************************************************/
int64_t camf_find(const uint8_t* buffer, uint64_t buffer_size, const char* name) {
	int64_t offset = 0;
	const CAMF_HEADER* rec;
	const char* rec_name;

	if (name == NULL) {
		return CAMF_ERR_ARG;
	}
	while (offset >= 0) {
		rec = camf_rec_at(buffer, buffer_size, (uint32_t)offset);
		if (rec == NULL) {
			break;
		}
		rec_name = camf_rec_name(rec);
		if (rec_name != NULL && strcmp(rec_name, name) == 0) {
			return offset;
		}
		offset = camf_next_rec(buffer, buffer_size, (uint32_t)offset);
	}
	return CAMF_ERR_NOT_FOUND;
}

const char* camf_rec_name(const CAMF_HEADER* rec) {
	if (rec == NULL) {
		return NULL;
	}
	return rec_str(rec, rec->hdr_offset.num);
}

uint32_t camf_rec_tag(const CAMF_HEADER* rec) {
	return (rec == NULL) ? 0 : rec->camf_tag.num;
}

/******************************************************************************
*******************************************************************************
* CMbT
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name: camf_cmbt_text
*
* Pointer to the text of a CMbT record and its length (which excludes the
* padding NULs). The text may contain newlines. NULL if not a valid CMbT.
******************************************************************************/
const char* camf_cmbt_text(const CAMF_HEADER* rec, uint32_t* length) {
	uint32_t size, value_off, len;
	const char* text;

	if (rec == NULL || rec->camf_tag.num != CMbT) {
		return NULL;
	}
	size      = rec_size(rec);
	value_off = rec->data_offset.num;
	if ((uint64_t)value_off + 4 > size) {
		return NULL;
	}
	len = rd32((const uint8_t*)rec + value_off);
	if ((uint64_t)value_off + 4 + len > size) {
		return NULL;
	}
	text = (const char*)rec + value_off + 4;
	/*The stored length can include trailing NUL padding*/
	while (len > 0 && text[len - 1] == '\0') {
		len--;
	}
	if (length != NULL) {
		*length = len;
	}
	return text;
}

/******************************************************************************
*******************************************************************************
* CMbM
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name: camf_cmbm_info
*
* Fill `info` with the format, element size, dimensions (size, logical axis,
* name) and data location of a CMbM record. Dimensions are in LISTED order,
* which is also the memory order (C order, last dimension fastest).
******************************************************************************/
int32_t camf_cmbm_info(const CAMF_HEADER* rec, CAMF_CMBM_INFO* info) {
	const uint8_t* base = (const uint8_t*)rec;
	uint32_t size, value_off, i;
	uint64_t elements = 1;
	uint64_t dims_end;

	if (rec == NULL || info == NULL) {
		return CAMF_ERR_ARG;
	}
	if (rec->camf_tag.num != CMbM) {
		return CAMF_ERR_WRONG_TYPE;
	}
	memset(info, 0, sizeof(*info));
	size      = rec_size(rec);
	value_off = rec->data_offset.num;
	if ((uint64_t)value_off + 12 > size) {
		return CAMF_ERR_BAD_RECORD;
	}
	info->format      = rd32(base + value_off);
	info->num_dims    = rd32(base + value_off + 4);
	info->data_offset = rd32(base + value_off + 8);
	info->elem_size   = camf_fmt_size(info->format);
	if (info->elem_size == 0) {
		return CAMF_ERR_BAD_FORMAT;
	}
	if (info->num_dims > CAMF_MAX_DIMS) {
		return CAMF_ERR_TOO_MANY_DIMS;
	}
	dims_end = (uint64_t)value_off + 12 + 12ULL * info->num_dims;
	if (dims_end > size) {
		return CAMF_ERR_BAD_RECORD;
	}
	for (i = 0; i < info->num_dims; i++) {
		const uint8_t* d = base + value_off + 12 + 12 * i;
		info->dims[i].size = rd32(d);
		info->dims[i].name = rec_str(rec, rd32(d + 4));
		info->dims[i].axis = rd32(d + 8);
		if (info->dims[i].name == NULL) {
			return CAMF_ERR_BAD_RECORD;
		}
		elements *= info->dims[i].size;
		if (elements > size) { /*cannot possibly fit; also guards overflow*/
			return CAMF_ERR_BAD_RECORD;
		}
	}
	if ((uint64_t)info->data_offset + elements * info->elem_size > size || info->data_offset < CAMF_REC_HDR_SIZE) {
		return CAMF_ERR_BAD_RECORD;
	}
	info->num_elements = (uint32_t)elements;
	info->data_bytes   = (uint32_t)(elements * info->elem_size);
	return CAMF_OK;
}

/*Pointer to the matrix elements, NULL if the record is not a valid CMbM*/
const void* camf_cmbm_data(const CAMF_HEADER* rec) {
	CAMF_CMBM_INFO info;
	if (camf_cmbm_info(rec, &info) != CAMF_OK) {
		return NULL;
	}
	return (const uint8_t*)rec + info.data_offset;
}

/******************************************************************************
* Function Name: camf_cmbm_copy
*
* Copy the raw matrix elements (little endian, C order) into `out`. Copies at
* most out_size bytes. Returns the number of bytes copied or a negative error.
******************************************************************************/
int64_t camf_cmbm_copy(const CAMF_HEADER* rec, void* out, uint32_t out_size) {
	CAMF_CMBM_INFO info;
	int32_t status;
	uint32_t n;

	if (out == NULL) {
		return CAMF_ERR_ARG;
	}
	status = camf_cmbm_info(rec, &info);
	if (status != CAMF_OK) {
		return status;
	}
	n = (info.data_bytes < out_size) ? info.data_bytes : out_size;
	memcpy(out, (const uint8_t*)rec + info.data_offset, n);
	return n;
}

/******************************************************************************
*******************************************************************************
* CMbP
*******************************************************************************
******************************************************************************/

/*Validate a CMbP and return its count and strings base. CAMF_OK or error.*/
static int32_t cmbp_header(const CAMF_HEADER* rec, uint32_t* count, uint32_t* base) {
	uint32_t size, value_off;
	if (rec == NULL) {
		return CAMF_ERR_ARG;
	}
	if (rec->camf_tag.num != CMbP) {
		return CAMF_ERR_WRONG_TYPE;
	}
	size      = rec_size(rec);
	value_off = rec->data_offset.num;
	if ((uint64_t)value_off + 8 > size) {
		return CAMF_ERR_BAD_RECORD;
	}
	*count = rd32((const uint8_t*)rec + value_off);
	*base  = rd32((const uint8_t*)rec + value_off + 4);
	if ((uint64_t)value_off + 8 + 8ULL * (*count) > size) {
		return CAMF_ERR_BAD_RECORD;
	}
	return CAMF_OK;
}

/*Number of name/value pairs in a CMbP, or a negative error*/
int32_t camf_cmbp_count(const CAMF_HEADER* rec) {
	uint32_t count, base;
	int32_t status = cmbp_header(rec, &count, &base);
	return (status == CAMF_OK) ? (int32_t)count : status;
}

/******************************************************************************
* Function Name: camf_cmbp_get
*
* Name and value strings of pair `index`. Either output pointer may be NULL.
* Values are often empty (IncludeBlocks) or the name of another record.
******************************************************************************/
int32_t camf_cmbp_get(const CAMF_HEADER* rec, uint32_t index, const char** name, const char** value) {
	const uint8_t* entry;
	const char *n, *v;
	uint32_t count, base;
	int32_t status = cmbp_header(rec, &count, &base);

	if (status != CAMF_OK) {
		return status;
	}
	if (index >= count) {
		return CAMF_ERR_ARG;
	}
	entry = (const uint8_t*)rec + rec->data_offset.num + 8 + 8 * index;
	n = rec_str(rec, (uint64_t)base + rd32(entry));
	v = rec_str(rec, (uint64_t)base + rd32(entry + 4));
	if (n == NULL || v == NULL) {
		return CAMF_ERR_BAD_RECORD;
	}
	if (name != NULL) {
		*name = n;
	}
	if (value != NULL) {
		*value = v;
	}
	return CAMF_OK;
}

/*Index of the pair whose name matches, or -1*/
int32_t camf_cmbp_search(const CAMF_HEADER* rec, const char* name) {
	int32_t count = camf_cmbp_count(rec);
	int32_t i;
	const char* n;

	if (name == NULL) {
		return CAMF_ERR_ARG;
	}
	for (i = 0; i < count; i++) {
		if (camf_cmbp_get(rec, (uint32_t)i, &n, NULL) == CAMF_OK && strcmp(n, name) == 0) {
			return i;
		}
	}
	return CAMF_ERR_NOT_FOUND;
}

/*Value of the pair whose name matches, or NULL*/
const char* camf_cmbp_value(const CAMF_HEADER* rec, const char* name) {
	const char* v = NULL;
	int32_t i = camf_cmbp_search(rec, name);
	if (i < 0 || camf_cmbp_get(rec, (uint32_t)i, NULL, &v) != CAMF_OK) {
		return NULL;
	}
	return v;
}

/******************************************************************************
*******************************************************************************
* Legacy API - kept for existing callers (the x3fsak Python package, x3_print.c)
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name: camf_find_sec_by_str
*
* Find a record by name. On success sec_size is the record size and the
* pointers are set. When nothing matches sec_size is 0xFFFFFFFF and both
* pointers are NULL.
******************************************************************************/
CAMF_SEC* camf_find_sec_by_str(uint8_t* buffer, uint64_t buffer_size, char* srch_str, CAMF_SEC* sec_ptr) {
	int64_t offset;
	CAMF_HEADER* rec;

	if (sec_ptr == NULL) {
		return NULL;
	}
	sec_ptr->sec_size.num  = 0xFFFFFFFF;
	sec_ptr->camf_hdr      = NULL;
	sec_ptr->camf_data_hdr = NULL;

	offset = camf_find(buffer, buffer_size, srch_str);
	if (offset < 0) {
		return sec_ptr;
	}
	rec = camf_rec_at(buffer, buffer_size, (uint32_t)offset);
	sec_ptr->sec_size.num  = rec_size(rec);
	sec_ptr->camf_hdr      = rec;
	sec_ptr->camf_data_hdr = (CAMF_DATA_HDR*)((uint8_t*)rec + rec->data_offset.num);
	return sec_ptr;
}

/*Copy matrix data from a CAMF_SEC (does nothing if it is not a valid CMbM)*/
void camf_cmbm_mat_cpy(CAMF_SEC* sec_hdr, uint8_t* buffer, uint32_t buffer_size) {
	if (sec_hdr != NULL) {
		camf_cmbm_copy(sec_hdr->camf_hdr, buffer, buffer_size);
	}
}
