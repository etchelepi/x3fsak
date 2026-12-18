/******************************************************************************
* File: x3fsak.h
*
* purpose: 	This is a toolkit for parsing an x3 file types. As long as they have
*			a supported file format, the fields can be parsed. And depending
*			on what camera, Meta Data or Raw Data can also be extracted.
*
* Creation Date:
*
* Engineer: Evan Tchelepi
*
* Table Of Contents:
*	
*		Common Functions: Shared by two or more sections
*
*		Directory Functions: These deal with the Generic X3 Formatting of the file
*
*   	CAMF Functions: These deal with Parsing Meta Data
*
*		RAW Data Functions: These deal with extracting the RAW data
*
******************************************************************************/

#ifndef X3FSAK_H
#define X3FSAK_H

/*Turn on or off threading. This is important for cross compiling*/
#define THREADED 1

/*Thread layouts for extract_x3_raw_buf_mt (one image). Measured on a Ryzen 9 7950X, sd Quattro H:
  top 78.7 ms, bottom 20.6, middle 20.7, CAMF 7.2 ms when decoded alone.*/
#define X3_THREADS_1		1	/*everything in sequence on the calling thread: ~127 ms, 100% of the thread busy*/
#define X3_THREADS_2		2	/*top | bottom + middle + CAMF: ~80 ms*/
#define X3_THREADS_4		4	/*top | bottom | middle | CAMF (the old layout): ~80 ms, half the threads idle most of the time*/
#ifndef X3_THREADS_DEFAULT
#define X3_THREADS_DEFAULT	X3_THREADS_2	/*used by extract_x3_raw_buf*/
#endif

/*Version of the exported functions and structs, returned by x3fsak_api_version(). Bump it when
  an exported signature or a struct that Python mirrors changes; the x3fsak Python package checks it.
  2: file / buffer sizes passed to extract_x3_dictionary_buf and extract_x3_raw_buf(_mt), which return 0 / -1
  3: extract_x3_raw_buf_split*/
#define X3FSAK_API_VERSION	3

/******************************************************************************
* INCLUDE SECTION
******************************************************************************/
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
/* #include <fcntl.h>
 #include <byteswap.h> */
#include <unistd.h>
#include <math.h>
#include <string.h>
#include "x3_defs.h"


/******************************************************************************
* Structre for Multi Threading of the layer function
******************************************************************************/
typedef struct extract_mt_args {
	uint8_t *raw_data_buffer;
	int data_len;		/*coded bytes of this stream*/
	int data_avail;		/*bytes that can be read from raw_data_buffer (to the end of the file)*/
	int status;			/*set by the job: 0 ok, -1 corrupt / truncated*/
	uint32_t seed;
	X3_RAW_LAYER * x3f_layer;
	X3_CAMF_DATA * x3_camf_data;
	HUFF_LUT * huff_lut;
} EXTRACT_MT_ARGS;

/******************************************************************************
* Function Headers
******************************************************************************/

/*Expand a huffman table of num_entries {code_size, code} pairs into a LUT. v2: image tables (empty entries
  skipped), v3: CAMF tables (end at the first empty entry). Return 0, or -1 for a corrupt table (LUT unusable).*/
#define X3_HUF_ENTRIES(table)	((int)(sizeof(table) / sizeof((table)[0])))	/*entries in a uint8_t [n][2] table*/
int populate_huff_lut_from_table_justified_v2 (uint8_t * huf_table, int num_entries, HUFF_LUT *lut);
int populate_huff_lut_from_table_justified_v3 (uint8_t * huf_table, int num_entries, HUFF_LUT *lut);

/* Directory Functions */
void get_dir_entry (X3_DIRECTORY *x3f_directory, X3_DIRECTORY_INDEX *x3_indexes);
void extract_x3_dictionary (FILE* fp,X3_DIRECTORY *x3f_directory);
void extract_x3_header (FILE* fp, X3_HEADER *file_header);
X3_HEADER* extract_x3_header_buf (uint8_t* buf);
/*buf holds the whole file (buf_size bytes). Returns 0, or -1 when the directory or a section
  does not fit the file (the directory is then left empty).*/
int  extract_x3_dictionary_buf (uint8_t* buf, uint64_t buf_size, X3_DIRECTORY *x3f_directory);
int  x3fsak_api_version(void);

/* CAMF Functions */
void allocate_x3_camf_data (X3_DICT_CAMF *x3f_camf, X3_CAMF_DATA* x3f_camf_data) ;
void deallocate_x3_camf_data (X3_CAMF_DATA* x3f_camf_data);
int  extract_camf(uint32_t seed, uint8_t *data_stream, int data_len, X3_CAMF_DATA * x3_camf_data, HUFF_LUT * huff_lut);
/*Decode only the CAMF section (no image). Returns 0 on success, -1 on failure.*/
int  extract_x3_camf_buf(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory, X3_CAMF_DATA* x3_camf_data);

/* RAW Data Functions */
int  allocate_x3_raw_data (X3_DICT_DATA *x3f_img, X3_RAW_DATA* x3f_raw_data, uint8_t sensor_type);	/*0, or -1 when out of memory*/
void deallocate_x3_raw_data (X3_RAW_DATA x3f_raw_data);
/*raw_file holds the whole file (file_size bytes). raw_data->layers[] must have dim and data set
  (allocate_x3_raw_data, or sized from the RAW section header).*/
int  extract_x3_raw_buf(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory,X3_RAW_DATA* raw_data,X3_CAMF_DATA* x3_camf_data);
/*Same as extract_x3_raw_buf with a choice of thread layout (X3_THREADS_*). The top layer is one
  serial stream and sets the time for 2 or 4 threads, so 2 is as fast as 4 for a single image;
  1 is the most efficient for batch work (run one image per CPU). Returns 0, or -1 for a file that
  cannot be decoded: no supported RAW / CAMF section, a corrupt huffman table, a section or layer that
  does not fit file_size, or a corrupt layer / CAMF stream. Nothing is read past file_size.*/
int  extract_x3_raw_buf_mt(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory,X3_RAW_DATA* raw_data,X3_CAMF_DATA* x3_camf_data, int threads);
/*Fastest decode of one image, using up to threads threads (any number, up to 256). Each layer's
  Huffman stream and the CAMF are cut into pieces decoded in parallel: the code resynchronises
  within a few symbols, so the pieces can be lined up afterwards, and each piece is added up into
  the output as soon as it lines up. The output is identical to extract_x3_raw_buf_mt. Best at the
  number of physical cores (16 on a Ryzen 9 7950X: ~9 ms for an sd Quattro H file); SMT threads
  don't help. Its decode loop is also leaner than extract_x3_raw_buf_mt's, so even for batch work
  a few threads per image use less CPU in total than extract_x3_raw_buf_mt with 1.
  threads <= 2 is the same as extract_x3_raw_buf_mt. Returns 0 or -1 as extract_x3_raw_buf_mt.*/
int  extract_x3_raw_buf_split(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory,X3_RAW_DATA* raw_data,X3_CAMF_DATA* x3_camf_data, int threads);





#endif
