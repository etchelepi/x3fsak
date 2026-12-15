#ifndef X3F_CAMF
#define X3F_CAMF
/******************************************************************************
* File: x3_camf.h
*
* Parsing of the DECODED CAMF (camera metadata) buffer. Decoding the CAMF
* section of the X3F file is done in x3fsak.c (extract_x3_camf_buf).
*
* Decoded CAMF is a chain of records that exactly tile the buffer:
*
*   +0x00  'CMbT' | 'CMbM' | 'CMbP'
*   +0x04  record version (0x00010000 for T/P, 0x00020000 for M)
*   +0x08  record size (offset of the next record)
*   +0x0C  offset of the NUL terminated record name
*   +0x10  offset of the value area
*   (all offsets are relative to the start of the record)
*
*   CMbT value: u32 length, then text (may contain '\n')
*   CMbM value: u32 format, u32 num_dims, u32 data_offset,
*               num_dims x { u32 size, u32 name_offset, u32 axis_index }
*               Data is C ordered in the order the dims are LISTED.
*               axis_index is a logical label and is sometimes out of order.
*   CMbP value: u32 count, u32 strings_base,
*               count x { u32 name_offset, u32 value_offset }
*               both relative to (record + strings_base), NUL terminated.
*
* Every function validates offsets against the record / buffer it is given,
* so a corrupt buffer returns an error instead of reading out of bounds.
* Strings returned point INTO the CAMF buffer; they live as long as it does.
*
* NOTE: the structs are overlaid on the buffer, so this assumes a little
* endian host (x86 / ARM little endian).
******************************************************************************/
#include "x3_defs.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CMb 0x624d43

/*CAMF ID's from the Metadata*/
#ifdef X3_LITTLE_ENDIAN
	#define MASK	0x00FFFFFF
	#define CMbM 	0x4d624d43
	#define CMbT 	0x54624d43
	#define CMbP	0x50624d43
#else
	#define MASK	0xFFFFFF00
	#define CMbM 	0x434d624d
	#define CMbT 	0x434d6254
	#define CMbP	0x434d6250
#endif

/*Return codes. Functions that return an offset / index / count use a
negative value for failure.*/
#define CAMF_OK				0
#define CAMF_ERR_NOT_FOUND	-1
#define CAMF_ERR_BAD_RECORD	-2	/*offsets point outside the record / buffer*/
#define CAMF_ERR_WRONG_TYPE	-3	/*e.g. asked for matrix data from a CMbT*/
#define CAMF_ERR_BAD_FORMAT	-4	/*unknown CMbM element format*/
#define CAMF_ERR_TOO_MANY_DIMS	-5
#define CAMF_ERR_ARG		-6	/*NULL pointer / index out of range*/

/*CMbM element formats (value of the format field)*/
#define CAMF_FMT_INT16		0
#define CAMF_FMT_UINT32		1
#define CAMF_FMT_INT32		2
#define CAMF_FMT_FLOAT32	3
#define CAMF_FMT_UINT8		5
#define CAMF_FMT_UINT16		6

#define CAMF_MAX_DIMS		8	/*Quattro files use at most 3*/

/************************** CAMF subsection struct **************************/

/*The common header at the start of every record*/
typedef struct camf_header {
    INT32_CHAR camf_tag;	/*'CMbT' 'CMbM' 'CMbP'*/
    INT32_CHAR type; 		/*Actually the record version: 0x00010000 or 0x00020000*/
    INT32_CHAR end_offset; 	/*Record size: offset of the next record*/
    INT32_CHAR hdr_offset; 	/*Offset of the name string*/
    INT32_CHAR data_offset; /*Offset of the value area*/
    char       id_string[]; /*Usually the name, but ALWAYS use hdr_offset (camf_rec_name)*/
} CAMF_HEADER;

/*-------------------------------------------------------------------*/
typedef struct camf_cmbt_header {
	INT32_CHAR  length;
    char        text[];
} CAMF_CMBT_HEADER;

/*-------------------------------------------------------------------*/
typedef struct camf_cmbm_dim_hdr {
	INT32_CHAR dim_size;	/*Number of elements along this dimension*/
	INT32_CHAR dim_id_off;	/*Offset of the dimension name (relative to the record)*/
	INT32_CHAR dim;			/*Logical axis index (not always the listed order)*/
} CAMF_CMBM_DIM_HDR;

typedef struct camf_cmbm_header {
	INT32_CHAR format;
	INT32_CHAR num_dim;
	INT32_CHAR data_off;	/*Offset of the matrix data (relative to the record)*/
	CAMF_CMBM_DIM_HDR dims[3];	/*Fixed at 3 for the legacy ctypes layout; use camf_cmbm_info()*/
} CAMF_CMBM_HEADER;

/*-------------------------------------------------------------------*/
typedef struct camf_cmbp_ele {
    INT32_CHAR name_offset;		/*relative to record + strings_base*/
    INT32_CHAR value_offset;	/*relative to record + strings_base*/
} CAMF_CMBP_ELE;

typedef struct camf_cmbp_header {
	INT32_CHAR num_ele;
	INT32_CHAR strings_base;	/*relative to the record*/
	CAMF_CMBP_ELE ele_table[];
} CAMF_CMBP_HEADER;

/*-------------------------------------------------------------------*/
typedef union camf_data_hdr {
    CAMF_CMBT_HEADER cmbt_hdr;
    CAMF_CMBM_HEADER cmbm_hdr;
    CAMF_CMBP_HEADER cmbp_hdr;
} CAMF_DATA_HDR;

/*Legacy compound struct used by the x3fsak Python package (do not change the layout).
sec_size is the record size on success and 0xFFFFFFFF when not found.*/
typedef struct camf_sec {
    INT32_CHAR      sec_size;
    CAMF_HEADER*    camf_hdr;
    CAMF_DATA_HDR*  camf_data_hdr;
} CAMF_SEC;

/*Decoded description of a CMbM record (filled by camf_cmbm_info)*/
typedef struct camf_cmbm_dim_info {
	uint32_t    size;
	uint32_t    axis;
	const char* name;
} CAMF_CMBM_DIM_INFO;

typedef struct camf_cmbm_info {
	uint32_t format;		/*CAMF_FMT_* */
	uint32_t elem_size;		/*bytes per element*/
	uint32_t num_dims;
	uint32_t num_elements;
	uint32_t data_bytes;	/*num_elements * elem_size*/
	uint32_t data_offset;	/*relative to the record*/
	CAMF_CMBM_DIM_INFO dims[CAMF_MAX_DIMS];
} CAMF_CMBM_INFO;

/******************************************************************************
* Record walking. `offset` is the offset of a record in the CAMF buffer.
******************************************************************************/
uint32_t     camf_fmt_size(uint32_t format);	/*0 for unknown formats*/
CAMF_HEADER* camf_rec_at(const uint8_t* buffer, uint64_t buffer_size, uint32_t offset);	/*NULL if invalid*/
int64_t      camf_next_rec(const uint8_t* buffer, uint64_t buffer_size, uint32_t offset);	/*-1 at the end*/
int32_t      camf_count_recs(const uint8_t* buffer, uint64_t buffer_size);
int32_t      camf_get_indices(const uint8_t* buffer, uint64_t buffer_size, uint32_t* offsets, uint32_t max_offsets);
int64_t      camf_find(const uint8_t* buffer, uint64_t buffer_size, const char* name);	/*offset or -1*/

/*Fields of a record (rec comes from camf_rec_at)*/
const char*  camf_rec_name(const CAMF_HEADER* rec);	/*NULL if bad*/
uint32_t     camf_rec_tag(const CAMF_HEADER* rec);	/*CMbT / CMbM / CMbP*/

/*CMbT*/
const char*  camf_cmbt_text(const CAMF_HEADER* rec, uint32_t* length);	/*NULL if not CMbT*/

/*CMbM*/
int32_t      camf_cmbm_info(const CAMF_HEADER* rec, CAMF_CMBM_INFO* info);
int64_t      camf_cmbm_copy(const CAMF_HEADER* rec, void* out, uint32_t out_size);	/*bytes copied*/
const void*  camf_cmbm_data(const CAMF_HEADER* rec);	/*pointer to the elements, NULL if bad*/

/*CMbP*/
int32_t      camf_cmbp_count(const CAMF_HEADER* rec);
int32_t      camf_cmbp_get(const CAMF_HEADER* rec, uint32_t index, const char** name, const char** value);
int32_t      camf_cmbp_search(const CAMF_HEADER* rec, const char* name);	/*index or -1*/
const char*  camf_cmbp_value(const CAMF_HEADER* rec, const char* name);	/*NULL if missing*/

/******************************************************************************
* Legacy API (kept so existing callers keep working)
******************************************************************************/
CAMF_SEC* camf_find_sec_by_str(uint8_t* buffer, uint64_t buffer_size, char* srch_str, CAMF_SEC* sec_ptr);
void      camf_cmbm_mat_cpy(CAMF_SEC* sec_hdr, uint8_t* buffer, uint32_t buffer_size);

#endif
