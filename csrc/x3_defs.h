/******************************************************************************
* X3_DEFS:
*			The following are all the defintions needed to deciper contents of
*			X3 style files. These should be defined such that any value is
*			obvious. As this should also be useful to understand X3 Formatting
******************************************************************************/
#ifndef X3_DEFS
#define X3_DEFS

#include <stdint.h>
#include <unistd.h>

/******************************************************************************
* DEFINE SECTION
******************************************************************************/
#define X3_LITTLE_ENDIAN 1	/*X3F data is little endian, as are the x86 / ARM hosts this is built for*/


/* I Really do Like the way this looks much more but "-Wall -ansi" hates it */
/*#define X3_HEADER_FOVB 		(uint32_t)'FOVb'
#define X3_DIRECTORY_SECD 	(uint32_t)'SECd'
#define X3_DIRECTORY_SECI 	(uint32_t)'SECi'
#define X3_DIRECTORY_SECP 	(uint32_t)'SECp'
#define X3_DIRECTORY_SECC 	(uint32_t)'SECc'
#define X3_DIRECTORY_CAMF 	(uint32_t)'CAMF'*/

#ifdef X3_LITTLE_ENDIAN
	#define X3_HEADER_FOVB 		0x464f5662
	#define X3_DIRECTORY_SECD 	0x53454364
	#define X3_DIRECTORY_SECI 	0x53454369
	#define X3_DIRECTORY_SECP 	0x53454370
	#define X3_DIRECTORY_SECC 	0x53454363
	#define X3_DIRECTORY_CAMF 	0x43414d46
#else                           
	#define X3_HEADER_FOVB 		0x62564f46   
	#define X3_DIRECTORY_SECD 	0x64434553   
	#define X3_DIRECTORY_SECI 	0x69434553   
	#define X3_DIRECTORY_SECP 	0x70434553   
	#define X3_DIRECTORY_SECC 	0x63434553   
	#define X3_DIRECTORY_CAMF 	0x464d4143  
#endif

/*#define INT32_CHAR_ARRAY(a,b,c,d) ( ((a) << 24) | ((b)<<16) | ((c)<<8) | (d))*/

/*The Directory Magic Numbers*/
/*8/8/8 RGB*/
#define X3F_UNCOMPRESSED 3
#define X3F_HUFF_DPCM 11
#define X3F_JPEG_FMT 18
/*Non 8/8/8 Formats*/
#define X3F_RAW_FMT 39		/*Quattro raw: sd Quattro H*/
#define X3F_RAW_FMT_SDQ 37	/*Quattro raw: sd Quattro (same IMAGQ header layout as 39)*/
#define X3F_IS_QUATTRO_RAW(fmt) ((fmt) == X3F_RAW_FMT || (fmt) == X3F_RAW_FMT_SDQ)

/*get_dir_entry() sets an index to this when the section is not in the file*/
#define X3_DIR_INDEX_NONE 0xFF


#define X3_EXT_DATA_SIZE_2_1 32
#define X3_EXT_DATA_SIZE_3_0 64

#define X3_WB_SIZE 32
#define MAX_NUM_X3_DIR_ENTRY 10

/*Set the size to 12 14 or 16. The size vs speedup are system dependent. But the memory usage increases
exponentally so more then 16 bits becomes a very massive lut and might break some assumptions in the
size i wrote into the function*/
#ifndef FAST_HUFF_LUT_SIZE	/*can be overridden at build time: -DFAST_HUFF_LUT_SIZE=14*/
#define FAST_HUFF_LUT_SIZE 12
#endif

/* Output. The library prints nothing unless it is built with X3FSAK_DEBUG defined (make DEBUG=1).
   Then X3_ERR() reports errors on stderr, and the ENABLE_DEBUG_PRINT blocks dump tables on stdout.
   The print_* functions always print when called: printing is what they are for.
   In a normal build X3_ERR() compiles to nothing; its arguments are still type-checked. */
#ifdef X3FSAK_DEBUG
#define ENABLE_DEBUG_PRINT 1
#define X3_ERR(...)		fprintf(stderr, __VA_ARGS__)
#else
#undef ENABLE_DEBUG_PRINT
#define X3_ERR(...)		do { if (0) fprintf(stderr, __VA_ARGS__); } while (0)
#endif

#define BSWAP_64(x)		 ((((x) & 0xff00000000000000ull) >> 56)	\
						| (((x) & 0x00ff000000000000ull) >> 40)	\
						| (((x) & 0x0000ff0000000000ull) >> 24)	\
						| (((x) & 0x000000ff00000000ull) >> 8)	\
   						| (((x) & 0x00000000ff000000ull) << 8)	\
   						| (((x) & 0x0000000000ff0000ull) << 24)	\
   						| (((x) & 0x000000000000ff00ull) << 40)	\
   						| (((x) & 0x00000000000000ffull) << 56))

/*#define BSWAP_32(x)		((((x) & 0xff000000u) >> 24) | (((x) & 0x00ff0000u) >> 8)	\
					| 	(((x) & 0x0000ff00u) << 8) | (((x) & 0x000000ffu) << 24))*/
#define BSWAP_32(x) (((x) >> 24) | (((x) & 0x00FF0000) >> 8) | (((x) & 0x0000FF00) << 8 ) | ((x) << 24 ))
#define BSWAP_16(x) (((x) >>  8) | (((x) & 0x0000FF00) << 8 ))

/*List of Sensor Types*/
#define ST_X3      0
#define ST_QUATTRO 1




/******************************************************************************
* Datatypes for the raw data (These are for use within the software and don't
* match the way the raw file is ncessairly setup
******************************************************************************/

/*Raw Data*/
typedef struct x3_raw_layer {
	uint16_t dim[2]; 	/*Because it's a 2D object*/
	uint16_t* data; 	/*Pointer to the data*/
} X3_RAW_LAYER;

typedef struct x3_raw_data {
	X3_RAW_LAYER layers[3];
} X3_RAW_DATA;

/*Meta Data*/
typedef struct x3_camf_data {
	uint32_t data_size; /*How many bytes of data do we have*/
	uint8_t* data; /*Pointer to the data*/
} X3_CAMF_DATA;

/******************************************************************************
* Other SECTION
******************************************************************************/



/******************************************************************************
* Struct Section:
* 		Each possible valid header section will have it's own struct defined
*		per version of the x3f format.
*		Then a Union of all of them as well
* 		This allows the size of the union to be read from the file, and fill
*		without needing to know what version we have. We can just read the
*		fields of the version of it that is actually loaded
* 		This should make the reading code a little cleaner to read
*		If a part of a struct is unused, there might be garbage in the rest
*		So don't try and read those sections the wrong way
******************************************************************************/

/* DICTIONARY STRUCTURE:

	x3_dict_header
		x3_dict_ptr_entry
			x3_dict_data
		x3_dict_ptr_entry
			x3_dict_data
		x3_dict_ptr_entry
			x3_dict_data
			
*/

/*TODO: This might break things*/
/*The idea is that we want to be able to access as a char array or as an int*/
typedef union int32_char {
	uint8_t  array[4]; /*We want */
	uint16_t  pair[2]; /*Bad Name*/
	uint32_t num;
} INT32_CHAR;


/************************** Directory subsection struct **************************/
typedef struct x3_data_sub_gen { /*Generic Version that matches all possible versions*/
	INT32_CHAR 	sec_id;
	INT32_CHAR 	fmt_ver;
} X3_DICT_GEN;

/*Untested. Don't have a camera with this property to verify*/
typedef struct x3_data_sub_prop {
	INT32_CHAR sec_id; /*Should be SECp*/
	INT32_CHAR prop_list_fmt_ver;
	uint32_t num_prop_entries;
	uint32_t char_fmt; /*0 = CHAR16 UNICODE*/
	uint32_t RESERVED; /*Wonder what this does*/
	uint32_t tot_len_chars; /*Len of name/value data in chars*/
} X3_DICT_PROP;

/*	The camf table makes no sense. It looks like it has a format type, and then
	it has fields to describe how to read the data after that*/
typedef struct x3_dict_camf_generic {
	INT32_CHAR  sec_id; /*Should be SECc*/
	INT32_CHAR  camf_list_fmt_ver;
	uint32_t camf_ver;
	uint32_t header_data[4];
} X3_DICT_CAMF_GEN;

/*This is version 5 of the CAMF header*/
typedef struct x3_dict_camf_ver5 {
	INT32_CHAR  sec_id; /*Should be SECc*/
	INT32_CHAR  camf_list_fmt_ver;
	uint32_t camf_ver;
	uint32_t size;
	uint32_t seed;
	uint32_t unknown[2]; /*What does this value mean? 0x41d4ccec 0x41d4ccec*/
	/*This looks like a huff table as well.
	 It seems like it does the same compression
	 as the iamge data, but it seems this is 
	very inefficent for actually saving space. 
	Why would anyone do it this way?*/
	uint8_t huf_table[10][2];
} X3_DICT_CAMF_V5;

/*We have a Union for all the possible CAMF versions*/
typedef union x3_data_sub_camf {
	X3_DICT_CAMF_GEN x3_camf_gen;
	X3_DICT_CAMF_V5  x3_camf_v5;
} X3_DICT_CAMF;


typedef struct x3_data_sub_imag {
	INT32_CHAR sec_id;
	INT32_CHAR img_fmt_ver;
	uint32_t data_type;
	uint32_t data_fmt;
	uint32_t img_cols;
	uint32_t img_rows;
	uint32_t row_size; /*in bytes (multiple of 4 32 bit aligned) 0 == huffman*/
} X3_DICT_IMAG;

typedef struct x3_data_sub_imagQ {
	INT32_CHAR sec_id;
	INT32_CHAR img_fmt_ver;
	uint32_t data_type;
	uint32_t data_fmt;
	uint32_t img_cols;
	uint32_t img_rows;
	uint32_t row_size; /*in bytes (multiple of 4 32 bit aligned) 0 == huffman*/
	uint16_t bottom_dim[2];
	uint16_t middle_dim[2];
	uint16_t top_dim[2];
	uint16_t seeds[4];
	uint8_t huf_table[16][2]; /*Is this always the same size for Quattro? 14 bits in 16 enteries*/
	uint32_t unknown; /*Seems like the Quattro has spacers*/
	uint32_t data_sizes[3];
} X3_DICT_IMAGQ;


/*We have a Union of all the Valid DICT headers*/
typedef union x3_dict_entry_info {
	X3_DICT_GEN  x3_gen;
	X3_DICT_PROP x3_prop;
	X3_DICT_CAMF x3_camf;
	X3_DICT_IMAG x3_imag;
	X3_DICT_IMAGQ x3_imagQ;
} X3_DICT_DATA;

/*GIves us the directory index so we can look up fields once and get to them later*/
typedef struct x3_directory_index {
	uint8_t x3_prop_index;
	uint8_t x3_camf_index;
	uint8_t x3_imag_index;
} X3_DIRECTORY_INDEX;
/****************************** Directory Struct *****************************/
typedef struct x3_dir_entry {
	uint32_t offset;
	uint32_t size;
	INT32_CHAR type;
	X3_DICT_DATA header; /*Lets store the header*/
} X3_DIR_ENTRY;

typedef struct x3_dir_full_header {
	INT32_CHAR sec_id; /*Should be SECd*/
	INT32_CHAR sec_ver;
	uint32_t num_entries;
	X3_DIR_ENTRY entries[MAX_NUM_X3_DIR_ENTRY]; /*Assuming the most is 10 right now*/
} X3_DIRECTORY;

/********************************* Header Struct *****************************/
typedef struct x3_header_generic { 
	/*uint8_t file_type_id[4];*/
	INT32_CHAR file_type_id;
	INT32_CHAR file_format_ver;
} X3_HEADER_GENERIC;

typedef struct x3f_header_2_0 {
	/*uint8_t file_type_id[4];*/
	INT32_CHAR file_type_id;
	INT32_CHAR file_format_ver;
	uint8_t unique_id[16];
	uint32_t markbits;
	uint32_t image_colums;
	uint32_t image_rows;
	uint32_t rotation;
} X3F_HEADER_2_0;

typedef struct x3f_header_2_1 {
	/*uint8_t file_type_id[4];*/
	INT32_CHAR file_type_id;
	INT32_CHAR file_format_ver;
	uint8_t unique_id[16];
	uint32_t markbits;
	uint32_t image_colums;
	uint32_t image_rows;
	uint32_t rotation;
	uint8_t white_balance[32];
	uint8_t ext_data_types[X3_EXT_DATA_SIZE_2_1];
	uint32_t ext_data[X3_EXT_DATA_SIZE_2_1];
} X3F_HEADER_2_1;

typedef struct x3f_header_4_0 {
	/*uint8_t file_type_id[4];*/
	INT32_CHAR file_type_id;
	INT32_CHAR file_format_ver;
	uint8_t unique_id[16];
	uint8_t unkown[16];
	uint32_t image_colums;
	uint32_t image_rows;
	uint32_t rotation;
	uint8_t ext_data_types[X3_EXT_DATA_SIZE_3_0];
	uint32_t ext_data[X3_EXT_DATA_SIZE_3_0];	
} X3F_HEADER_4_0;

typedef union x3_header {
	X3_HEADER_GENERIC x3_generic;
	X3F_HEADER_2_0 x3f_2_0;
	X3F_HEADER_2_1 x3f_2_1;
	X3F_HEADER_4_0 x3f_4_0;
} X3_HEADER;


/************************** DATA DECODING subsection structs **************************/
/*The code word huff needs to be expanded into a LUT that has*/
typedef struct huff_lut {
	int32_t codedata_len[ 1 << FAST_HUFF_LUT_SIZE]; /*The length of the code and then the data it represents*/
	int32_t code_mask[ 1 << FAST_HUFF_LUT_SIZE];/*Presave the code_len as a bitmask to use*/
	int32_t max_bit_len; /*Whats our longest bit sequence word*/
	int32_t sign_mask[ 1 << FAST_HUFF_LUT_SIZE]; /*The mask to use to get the sign*/
} HUFF_LUT;



#endif
