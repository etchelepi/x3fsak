/******************************************************************************
* File: x3fsak.c
*
* purpose: 	This is a toolkit for parsing an x3 file type. As long as they have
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

#include "x3fsak.h"
#ifdef THREADED
	#include <pthread.h> 
#endif

/******************************************************************************
*******************************************************************************
* Common Functions
*******************************************************************************
******************************************************************************/

/*These are MACRO's for the below function. The optomizer is not doing a good job unrolling the loops or inlining
functions. This is a way to make it a bit easier*/
/*memcpy + __builtin_bswap32 compiles to the same mov + bswap as a cast load, without the unaligned /
strict aliasing undefined behaviour (benchmarked: no measurable difference)*/
/*Never reads at or past data_avail (the bytes left in the file buffer): past it, zeros are shifted
in and the caller checks afterwards whether any of them were used. The bounds test only runs on the
refill (once per 32 bits) so it costs nothing measurable.*/
#define UPDATE_BUFFER() 	if(bits < 32) {\
                            uint32_t word_ = 0;\
                            if(index + 4 <= data_avail) {\
                                memcpy(&word_, data_stream+index, 4);\
                                word_ = __builtin_bswap32(word_);\
                            } else {\
                                int k_;\
                                for(k_ = 0; k_ < 4; k_++) word_ = (word_ << 8) | ((index + k_ < data_avail) ? data_stream[index + k_] : 0);\
                            }\
                            shifter = (shifter << 32UL) + word_;\
                            index = index + 4; \
                            bits  = bits + 32; }

/*
HC = h_code
HCD = h_codedatalen
HM = h_mask
S = shifter
HL = huff_lut
B = bit
ML = max_len
PX = pixel
*/   
#define EXTRACT_PIXEL(HC,HCD,HM,S,HL,B,ML,MBLM,PX) \
    (HC)			= ((S) >> ((B) - ML)) & (MBLM);\
    (HCD)           = *(((HL)->codedata_len) + (HC));\
	(B) = (B) - (HCD);\
    if((HCD) <= ML ) {\
        PX = PX + (*(((HL)->code_mask) + (HC)));\
    } else {\
        HM = *(((HL)->code_mask)+(HC));\
        if((*(((HL)->sign_mask)+HC))) {\
            PX = PX + (((S) >> (B)) & (*(((HL)->code_mask)+(HC))));\
        } else {\
            PX = PX - ((HM) - (((S) >> (B)) & (*(((HL)->code_mask)+(HC)))));\
        }\
    }

/******************************************************************************/
void print_recovered_value (int h_mask,int decoded_data,int row,int sign, int total_len) {
	if(row == 0) {
		if(total_len <= 8) {
			if(sign) {
				printf("%4d(%2d)",decoded_data,total_len);
			} else {
				printf("%4d(%2d)",(0-(h_mask - decoded_data)),total_len);
			}
		} else {
			if(sign) {
				printf("%8d",decoded_data);
			} else {
				printf("%8d",(0-(h_mask - decoded_data)));
			}
		}
	}
}

#if FAST_HUFF_LUT_SIZE < 8
#error "FAST_HUFF_LUT_SIZE must be at least 8: a huffman code is up to 8 bits"
#endif
/******************************************************************************
* Function Name: huff_lut_build
* Purpose:	Expand a huffman table into the FAST_HUFF_LUT_SIZE bit lookup
*			table the decoders use. The table is num_entries pairs of
*			{code_size, code}; entry i is the code for a value of i data bits.
* Details/Notes:	The code is stored left justified in a byte: code_size bits
*			(1 to 8) and the low bits zero. Entry i then fills the
*			2^(FAST_HUFF_LUT_SIZE - code_size) slots starting at
*			code << (FAST_HUFF_LUT_SIZE - 8), all inside the LUT. A corrupt
*			file can break that, so each entry is checked before it is
*			written: on a bad entry this returns -1 and the LUT must not be
*			used. Returns 0 when the LUT is good.
*			stop_at_empty: 1 ends the table at the first entry with code
*			size 0 (CAMF tables), 0 skips such entries (image tables).
******************************************************************************/
static int huff_lut_build (const uint8_t * huf_table, int num_entries, int stop_at_empty, HUFF_LUT *lut) {
	int i, j;
	int code_size, code, total_size;
	int power2, base_index;
	int sign, sign_dir, mask, adj_data;

	lut->max_bit_len = 0;
	for(i = 0; i < (1<<FAST_HUFF_LUT_SIZE); i++) {
		lut->codedata_len[i] 	= 0;
		lut->code_mask[i] 		= 0;
		lut->sign_mask[i] 		= 0;
	}
	if(huf_table == NULL || num_entries < 0 || num_entries > 16) { /*16 entries = values of up to 15 bits*/
		X3_ERR("ERROR: huffman table: bad table (%d entries)\n", num_entries);
		return -1;
	}

	for(i = 0; i < num_entries; i++) {
		code_size 	= huf_table[2*i]; 	/*How big the code is*/
		code 		= huf_table[2*i+1];	/*The code, left justified*/
		if(code_size == 0) {
			if(stop_at_empty) {
				break;
			}
			continue;
		}
		if(code_size > 8 || (code & ((1 << (8 - code_size)) - 1)) != 0) {
			X3_ERR("ERROR: huffman table entry %d (code size %d, code 0x%02x) is invalid: corrupt file?\n", i, code_size, code);
			return -1;
		}
		if(code_size > lut->max_bit_len) {
			lut->max_bit_len = code_size;
		}
		total_size 	= code_size + i;
		power2 		= 1 << (FAST_HUFF_LUT_SIZE - code_size);	/*How many slots this code fills*/
		base_index 	= code << (FAST_HUFF_LUT_SIZE - 8);		/*The first of them*/
		sign 		= i ? (1 << (i-1)) : 0; 	/*no sign bit for 0 data bits (1 << -1 is undefined)*/
		mask 		= (1 << i) - 1;
		/*Extend all the data*/
		for(j = 0; j < power2; j++) {
			sign_dir = (1 << (FAST_HUFF_LUT_SIZE - (code_size+1))) & j; /*We are going to save if it's pos or neg*/
			lut->codedata_len[base_index+j] 	= total_size;
			lut->sign_mask[base_index+j] 		= sign_dir;
			if(total_size <= FAST_HUFF_LUT_SIZE) { /*The data fits in the LUT index: store the value itself*/
				adj_data = (j >> (FAST_HUFF_LUT_SIZE - total_size)) & mask; /*align and mask it (only here: the shift must not be negative)*/
				lut->code_mask[base_index+j] = (sign & adj_data) ? adj_data : 0 - (mask - adj_data);
			} else {
				lut->code_mask[base_index+j] = mask;
			}
		}
	}
	return 0;
}

/*Image layer tables: empty entries are skipped. Returns 0, or -1 for a corrupt table (see huff_lut_build)*/
int populate_huff_lut_from_table_justified_v2 (uint8_t * huf_table, int num_entries, HUFF_LUT *lut) {
	return huff_lut_build(huf_table, num_entries, 0, lut);
}

/*CAMF tables: the table ends at the first empty entry. Returns 0, or -1 for a corrupt table*/
int populate_huff_lut_from_table_justified_v3 (uint8_t * huf_table, int num_entries, HUFF_LUT *lut) {
	return huff_lut_build(huf_table, num_entries, 1, lut);
}


/******************************************************************************
*******************************************************************************
* Directory Functions
*******************************************************************************
******************************************************************************/


/******************************************************************************
* Function Name: get_dir_entry
*
* Purpose: Search through a directory table 
*
* Details/Notes:
******************************************************************************/
void get_dir_entry (X3_DIRECTORY *x3f_directory, X3_DIRECTORY_INDEX *x3_indexes) {
	int i = 0;
	X3_DICT_DATA * sel_dic_header;
	/*Mark everything as missing so callers can tell when a section is not found*/
	x3_indexes->x3_prop_index = X3_DIR_INDEX_NONE;
	x3_indexes->x3_camf_index = X3_DIR_INDEX_NONE;
	x3_indexes->x3_imag_index = X3_DIR_INDEX_NONE;
	/*Move through the Directories to find the RAW entry*/
	for(i = 0; i < x3f_directory->num_entries; i++) {
		sel_dic_header = &x3f_directory->entries[i].header;
		switch (BSWAP_32(sel_dic_header->x3_gen.sec_id.num)) {
			case X3_DIRECTORY_SECP:
				x3_indexes->x3_prop_index = i;
				break;
			case X3_DIRECTORY_SECI:
				if (X3F_IS_QUATTRO_RAW(x3f_directory->entries[i].header.x3_imagQ.data_fmt)) {
					x3_indexes->x3_imag_index = i;
				}
				break;
			/*case X3_DIRECTORY_SECC:*/
			case X3_DIRECTORY_SECC:
				x3_indexes->x3_camf_index = i;
				break;
			default:
				#ifdef ENABLE_DEBUG_PRINT
				printf("DIR VALUE %4.4s\n",sel_dic_header->x3_gen.sec_id.array);
				#endif
				break;
		}
	}
}

/******************************************************************************
* Function Name: extract_x3_header
* Purpose: 
* Details: 	The headers for the differnet X3 formats can be a different size.
*			Instead of trying to read the right number of bytes, we have a
*			UNION of all possible headers. We read the size of the UNION which
*			is the largest header.
*			
*			All the headers have the same important information byte aligned
*			So we just need to read the UNION member that matches the version
*			of the file we find in: 	file_type_id
*										file_format_ver
*
*			The rest of the data in the UNION is garbage from non matching
*			versions
******************************************************************************/
void extract_x3_header (FILE* fp, X3_HEADER *file_header) {
	int num_bytes = 0;
	fseek(fp, 0, SEEK_SET); /*Search to the start of the file*/
	/*Save the contents of the header into the provided header pointer*/
	/*num_bytes = read(fp,file_header,(int)sizeof(X3_HEADER));*/
	num_bytes = fread(file_header,(int)sizeof(char),(int)sizeof(X3_HEADER),fp);
	if( num_bytes != sizeof(X3_HEADER) ) {
		X3_ERR("There was an issue reading the file. Expected: %ld Bytes. Read: %d\n",(long int)sizeof(X3_HEADER),num_bytes);
	}
}

X3_HEADER* extract_x3_header_buf (uint8_t* buf) {
	/*We just have to return a pointer to the front of the file*/
	return (X3_HEADER*)buf;
}
/******************************************************************************
* Function Name: extract_x3_dictionary
* Purpose:
* Details:	Inside the X3 file, there is a diectionary of the contents. It lets
*			us know what is in the file, and where it is, so we can then
*			extract that data.
*			
*			To find the location of the Dictionary, we have to go to the END of
*			the file. Those last 4 bytes are the offset to the DICT.
*			
*			We then move to that offset, and read the first 12 bytes:
*																	sec_id[4]
*																	sec_ver[4]
*																	num_entries
*			We then read the size of an entery for num_entries times
*			but not more then MAX_NUM_X3_DIR_ENTRY
*																	offset
*																	size
*																	type[4]
*			We also are going to store the header that is at that offset
*			Because it will make it easier to look up when we need it
*
*			Formatting of the file
*			0x00 - This is the Start of the X3 File
*			...
*			...
*	------> 0xD1 	- Dictionary Section ID
*	|		0xD1+1 	- Dictionary Section Version
*	|		0xD1+2 	- Dictionary Num Enteries
*	|		0xE1 	- Entery 1 Offset
*	|		0xE1+1 	- Entery Size
*	|		0xE1+2 	- Entery Type
*	|		...
*	|		...
*	|		0xEn 	- Entery n Offset
*	|		0xEn+1 	- Entery Size
*	|		0xEn+2 	- Entery Type
*	|		...
*	|		...
*	|		...
*	|		0xDE 	- Directory Entery Contents (X3_DICT_DATA) Can be quite Large
*	|		0xDE+1 	- Directory Entery Contents (X3_DICT_DATA) Can be quite Large
*	|		...
*	|		0xDE+n 	- Directory Entery Contents (X3_DICT_DATA) Can be quite Large
*	|		...
*	|		...
*	|		...
*	|______	0xXX	- The end of the file. This is the location of that first item
*
******************************************************************************/
void extract_x3_dictionary (FILE* fp,X3_DIRECTORY *x3f_directory) {
	int dir_offset;
	int i;	
	int num_bytes = 0;
	X3_DICT_DATA *tmp_dir_ptr;
	/*The Offset in the file for the DICT offset is:*/
	fseek(fp, -4, SEEK_END);
	
	num_bytes = fread(&dir_offset,(int)sizeof(char),4,fp);
	if(num_bytes != 4) {
		X3_ERR("FAILED TO READ END OF FILE\n");
	}
	/*Go there and start reading*/
	fseek(fp, dir_offset, SEEK_SET);
	
	num_bytes = fread(x3f_directory,(int)sizeof(char),12,fp) ;
	/*if(read(fp,x3f_directory,12) != 12) {*/
	if (num_bytes != 12 ) {
		X3_ERR("ERROR: FAILED TO READ HEADER\n");
	}
	if (x3f_directory->num_entries > MAX_NUM_X3_DIR_ENTRY) {	/*would overflow entries[]*/
		X3_ERR("ERROR: %u directory entries (max %d)\n",x3f_directory->num_entries,MAX_NUM_X3_DIR_ENTRY);
		x3f_directory->num_entries = 0;
	}
	/*Read into the Header*/
	for(i =0; i < x3f_directory->num_entries ; i++) {
		/*if(read(fp,&x3f_directory->entries[i],12) != 12) {*/
		num_bytes = fread(&x3f_directory->entries[i],(int)sizeof(char),12,fp);
		if( num_bytes != 12) {
			X3_ERR("ERROR: FAILED TO READ HEADER\n");
		}
	}
	/*SEEK and then read Read into the Header*/
	for(i =0; i < x3f_directory->num_entries ; i++) {
		tmp_dir_ptr = &(x3f_directory->entries[i].header);
		fseek(fp,x3f_directory->entries[i].offset , SEEK_SET);
		/* if (read(fp,tmp_dir_ptr,sizeof(X3_DICT_DATA)) != sizeof(X3_DICT_DATA)) { */
		num_bytes = fread(tmp_dir_ptr,(int)sizeof(char),sizeof(X3_DICT_DATA),fp);
		if ( num_bytes != sizeof(X3_DICT_DATA)) {
			X3_ERR("ERROR: FAILED TO READ ENTRY DATA\n");	
		}
	}
}

/*This version reads the directory from a buffer holding the whole file.
Returns 0, or -1 when the directory or one of its sections does not fit in buf_size
(a truncated or corrupt file). On -1 the directory is left empty (num_entries 0), so
get_dir_entry finds nothing and the extract functions refuse it too.*/
int extract_x3_dictionary_buf (uint8_t* buf, uint64_t buf_size, X3_DIRECTORY *x3f_directory) {
	uint32_t dir_offset;
	uint32_t i;
	uint64_t copy_len;
	X3_DIR_ENTRY *entry;

	memset(x3f_directory, 0, sizeof(X3_DIRECTORY));
	if (buf == NULL || buf_size < 4 + 12) {
		X3_ERR("ERROR: extract_x3_dictionary_buf: buffer too small (%llu bytes)\n",(unsigned long long)buf_size);
		return -1;
	}
	/*The last 4 bytes of the file are the offset of the directory*/
	memcpy(&dir_offset, buf + (buf_size - 4), 4);
	if ((uint64_t)dir_offset + 12 > buf_size - 4) {
		X3_ERR("ERROR: extract_x3_dictionary_buf: directory offset %u is outside the file\n",dir_offset);
		return -1;
	}
	/*Go there and start reading: sec_id, sec_ver, num_entries*/
	memcpy(x3f_directory, buf + dir_offset, 12);
	if (x3f_directory->num_entries > MAX_NUM_X3_DIR_ENTRY ||
			(uint64_t)dir_offset + 12 + 12 * (uint64_t)x3f_directory->num_entries > buf_size - 4) {
		X3_ERR("ERROR: extract_x3_dictionary_buf: %u directory entries do not fit (max %d)\n",x3f_directory->num_entries,MAX_NUM_X3_DIR_ENTRY);
		memset(x3f_directory, 0, sizeof(X3_DIRECTORY));
		return -1;
	}
	/*Each entry: offset, size, type. Then keep a copy of the header at the start of its section*/
	for (i = 0; i < x3f_directory->num_entries; i++) {
		entry = &(x3f_directory->entries[i]);
		memcpy(entry, buf + dir_offset + 12 + 12 * i, 12);
		if ((uint64_t)entry->offset + entry->size > buf_size) {
			X3_ERR("ERROR: extract_x3_dictionary_buf: section %u (offset %u size %u) does not fit the file\n",i,entry->offset,entry->size);
			memset(x3f_directory, 0, sizeof(X3_DIRECTORY));
			return -1;
		}
		copy_len = entry->size < sizeof(X3_DICT_DATA) ? entry->size : sizeof(X3_DICT_DATA);	/*the rest stays 0*/
		memcpy(&(entry->header), buf + entry->offset, (size_t)copy_len);
	}
	return 0;
}



/******************************************************************************
*******************************************************************************
* CAMF Extraction Functions
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name: allocate_x3_camf_data
*
* Purpose: 	This takes the header of the metadata section, and allocates memory
*			for it. The metadata is weird, and right now we just decompress it
*			and let some other function handle parsing it.
*
* Details/Notes:	There appears to be a lot of versions of the metadata. I do
*					not know what the others really look like. So the default
*					is to just fall through. To add support it would be done in
*					the corresponding case statment.
*
******************************************************************************/
void allocate_x3_camf_data (X3_DICT_CAMF *x3f_camf, X3_CAMF_DATA* x3f_camf_data) {
	/*How to allocate the CAMF data depends on the version.*/
	switch(x3f_camf->x3_camf_gen.camf_ver) {
		case 5 : /*This is likley for Quattro ones, the only one I understand*/
			/*Save the size*/
			x3f_camf_data->data_size = x3f_camf->x3_camf_v5.size;
			/*Allocate the Data*/
			x3f_camf_data->data = malloc( (x3f_camf_data->data_size) * sizeof(uint8_t));
			break;
		case 4 :
		case 3 :
		case 2 :
		case 1 :
		default :
			X3_ERR("\n This CAMF metadata [Ver %d] is not yet supported\n",x3f_camf->x3_camf_gen.camf_ver);
	}

}

/******************************************************************************
* Function Name: deallocate_x3_camf_data
*
* Purpose:	We need to free the memory for the camf data. It's pretty basic.
*			we just free the only element in it.
*
* Details/Notes:	
******************************************************************************/
void deallocate_x3_camf_data (X3_CAMF_DATA* x3f_camf_data) {
	free(x3f_camf_data->data);
}

/******************************************************************************
* Function Name: 	extract_camf_byte
* Purpose: 			Extract a byte from CAMF
* TODO: This function seems uncessary. It should be the same as the extract
*		pixel logic. But it's 8 bits instead of 16. A common ver is needed
******************************************************************************/
int extract_camf_byte(uint64_t* shifter_ptr, HUFF_LUT * huff_lut, int32_t* bit_ptr, int max_len, uint32_t byte, int index) {
    int32_t code_mask = (1 << max_len) - 1;
    int32_t h_code;	                            /*The code is where in the table to read*/
    int32_t h_mask;                             /*This is either the MASK or the DATA depending on the size*/
	int32_t h_codedatalen;                      /*How much Data to remove*/
	int32_t h_sign_mask;                        /*Sign Bit*/
	int32_t decoded_data;
	int32_t local_byte;
    
    h_code			= ((*shifter_ptr) >> ((*bit_ptr) - max_len)) & code_mask; /*This gives us the index*/
    h_codedatalen 	= *((huff_lut->codedata_len) + h_code); /*We need to know the length*/
	(*bit_ptr) = (*bit_ptr) - h_codedatalen; /*Remove the bits we read*/
    if(h_codedatalen <= max_len ) { /*we already know the answer*/
        decoded_data = *((huff_lut->code_mask) + h_code);
        local_byte = byte + decoded_data;
    } else {
        h_mask    		= *((huff_lut->code_mask)+h_code);
        h_sign_mask 	= *((huff_lut->sign_mask)+h_code);
        decoded_data = ((*shifter_ptr) >> (*bit_ptr)) & h_mask; /*Then we decode the data*/
        if(h_sign_mask) { /*We now set the value of the pixel. These are all differences*/
            local_byte = byte + decoded_data;
        } else {
            local_byte = byte - (h_mask - decoded_data);
        }
    }
	/*if(index < 200) {
		printf("MASK-[%8d] LEN-[%8d] CODE-[%8d] DECODED-[%8d] BYTE-[%8d (%c)]\n",h_mask,h_codedatalen,h_code,decoded_data,byte,byte);
	}*/
    return local_byte;
}





/******************************************************************************
* Function Name: extract_camf
* Purpose: We extract the CAMF data from the raw file
******************************************************************************/
int extract_camf(	uint32_t seed,
					uint8_t *data_stream,
					int data_len,
					X3_CAMF_DATA * x3_camf_data,
					HUFF_LUT * huff_lut) {
	/*Variables needed for the function*/
	uint8_t* data_ptr = x3_camf_data->data;
	uint32_t bytes_extracted = 0; /*We need to keep track of how many bytes we are reading*/
	int max_bitlen 		= FAST_HUFF_LUT_SIZE; /*Must match the width the LUT was built with*/
	int32_t index;
	int32_t bits;
	int32_t i;
	uint32_t next;
	uint64_t shifter = 0; /*This is what we hold our data in for our shifts*/

	uint32_t byte = seed; /*We init it to the seed value*/

	if (data_ptr == NULL || data_stream == NULL || data_len < 8) {
		X3_ERR("ERROR: extract_camf: no data (len %d)\n",data_len);
		return -1;
	}

	/*Preload data into the shifter*/
	shifter = 	((uint64_t)data_stream[0]<< 56UL) |
				((uint64_t)data_stream[1]<< 48UL) |
				((uint64_t)data_stream[2]<< 40UL) |
				((uint64_t)data_stream[3]<< 32UL) |
			 	((uint64_t)data_stream[4]<< 24UL) |
				((uint64_t)data_stream[5]<< 16UL) |
				((uint64_t)data_stream[6]<< 8UL)  |
				(uint64_t)(data_stream[7]);
	index = 8; /*The next location to read from*/
	bits = 64;

	while (bytes_extracted < x3_camf_data->data_size) { /*We need to loop through all the compressed*/
		/*Keep at least 32 bits in the shifter. Never read past data_len: past the end
		we shift in zeros, and give up if a real symbol would need them.*/
		if (bits < 32) {
			if (index + 4 <= data_len) {
				memcpy(&next, data_stream+index, 4);
				next = __builtin_bswap32(next);
			} else {
				if (index >= data_len + 8) {
					X3_ERR("ERROR: extract_camf: ran out of data after %u of %u bytes\n",bytes_extracted,x3_camf_data->data_size);
					return -1;
				}
				next = 0;
				for (i = 0; i < 4; i++) {
					next = (next << 8) | ((index + i < data_len) ? data_stream[index + i] : 0);
				}
			}
			shifter = (shifter << 32UL) + next;
			index   = index + 4;
			bits    = bits + 32;
		}
		byte = extract_camf_byte(&shifter,huff_lut,&bits,max_bitlen,byte,bytes_extracted);
		*(data_ptr+(bytes_extracted)) = (byte & 0xff);
		bytes_extracted = bytes_extracted + 1;
	}
	return 0;
}

void* extract_camf_mt 	(void* vargs) {
	EXTRACT_MT_ARGS* args 		= (EXTRACT_MT_ARGS*) vargs;
	uint8_t *camf_ptr 	        = args->raw_data_buffer;
	int data_len 				= args->data_len;
	uint32_t seed 				= args->seed;
	X3_CAMF_DATA * x3_camf_data = args->x3_camf_data;
	HUFF_LUT * huff_lut 		= args->huff_lut;

	args->status = extract_camf( 	seed,
					camf_ptr,
					data_len,
					x3_camf_data,
					huff_lut);
	return 0; /*the result is in args->status*/
}

/******************************************************************************
* Function Name: camf_payload
*
* Locate the coded CAMF payload inside the file buffer. The type 5 SECc
* section is: 28 byte header, 28 byte Huffman table area, u32 payload length,
* then the payload (sizeof(X3_DICT_CAMF_V5) + 8 == 0x38 is the length field).
* Returns 0 and sets ptr/len (bytes available for the decoder, which may read
* a little past the payload into the rest of the section), -1 if invalid.
******************************************************************************/
static int camf_payload(uint8_t* raw_file, uint64_t file_size, X3_DIR_ENTRY* entry, uint8_t** ptr, int* len) {
	const uint32_t hdr = sizeof(X3_DICT_CAMF_V5) + 12;	/*0x3C: start of the payload*/
	uint32_t payload_len;

	if (entry->header.x3_camf.x3_camf_gen.camf_ver != 5) {
		X3_ERR("ERROR: CAMF type %u is not supported (only type 5 / Quattro)\n",entry->header.x3_camf.x3_camf_gen.camf_ver);
		return -1;
	}
	if (entry->size < hdr || (uint64_t)entry->offset + entry->size > file_size) {
		X3_ERR("ERROR: CAMF section (offset %u size %u) does not fit the file\n",entry->offset,entry->size);
		return -1;
	}
	payload_len = *((uint32_t*)(raw_file + entry->offset + hdr - 4));
	if (payload_len > entry->size - hdr) {
		X3_ERR("ERROR: CAMF payload length %u larger than its section\n",payload_len);
		return -1;
	}
	*ptr = raw_file + entry->offset + hdr;
	*len = (int)(entry->size - hdr);
	return 0;
}

/******************************************************************************
* Function Name: extract_x3_camf_buf
*
* Decode ONLY the CAMF metadata (no image data). x3_camf_data->data must hold
* at least the decoded size: allocate_x3_camf_data() sets that up, or use
* x3_camf_v5.size from the directory entry.
* Returns 0 on success, -1 on failure.
******************************************************************************/
int extract_x3_camf_buf(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory, X3_CAMF_DATA* x3_camf_data) {
	X3_DIRECTORY_INDEX dir_index;
	X3_DIR_ENTRY* entry;
	HUFF_LUT camf_lut;
	uint8_t* payload;
	int payload_len;

	get_dir_entry (x3f_directory, &dir_index);
	if (dir_index.x3_camf_index == X3_DIR_INDEX_NONE) {
		X3_ERR("ERROR: extract_x3_camf_buf: no CAMF section in this file\n");
		return -1;
	}
	entry = &(x3f_directory->entries[dir_index.x3_camf_index]);
	if (camf_payload(raw_file, file_size, entry, &payload, &payload_len) != 0) {
		return -1;
	}
	if (x3_camf_data == NULL || x3_camf_data->data == NULL || x3_camf_data->data_size < entry->header.x3_camf.x3_camf_v5.size) {
		X3_ERR("ERROR: extract_x3_camf_buf: output buffer must hold %u bytes\n",entry->header.x3_camf.x3_camf_v5.size);
		return -1;
	}
	x3_camf_data->data_size = entry->header.x3_camf.x3_camf_v5.size;
	if (populate_huff_lut_from_table_justified_v3 ((uint8_t*)(entry->header.x3_camf.x3_camf_v5.huf_table),
			X3_HUF_ENTRIES(entry->header.x3_camf.x3_camf_v5.huf_table), &camf_lut) != 0) {
		return -1;
	}
	return extract_camf(entry->header.x3_camf.x3_camf_v5.seed, payload, payload_len, x3_camf_data, &camf_lut);
}

/******************************************************************************
*******************************************************************************
* RAW Extraction Functions
*******************************************************************************
******************************************************************************/


/******************************************************************************
* Function Name: allocate_x3_raw_data
* Purpose:
* Details/Notes: Sets the dims and allocates the three layer buffers from the
*					RAW section header. Returns 0, or -1 when out of memory
*					(nothing is left allocated then). Used by the C test
*					programs; the x3fsak Python package allocates the layers with numpy.
******************************************************************************/
int allocate_x3_raw_data (X3_DICT_DATA *x3f_img, X3_RAW_DATA* x3f_raw_data, uint8_t sensor_type) {
	int i;
	size_t size = 0;
	/*I do not think there are any other sensor types besides merril*/
	switch (sensor_type) {
		case ST_QUATTRO:
			x3f_raw_data->layers[0].dim[0] = x3f_img->x3_imagQ.bottom_dim[0];
			x3f_raw_data->layers[0].dim[1] = x3f_img->x3_imagQ.bottom_dim[1];
			x3f_raw_data->layers[1].dim[0] = x3f_img->x3_imagQ.middle_dim[0];
			x3f_raw_data->layers[1].dim[1] = x3f_img->x3_imagQ.middle_dim[1];
			x3f_raw_data->layers[2].dim[0] = x3f_img->x3_imagQ.top_dim[0];
			x3f_raw_data->layers[2].dim[1] = x3f_img->x3_imagQ.top_dim[1];
			break;
		default :
			for(i = 0 ; i < 3; i++) {
				x3f_raw_data->layers[i].dim[0] = x3f_img->x3_imag.img_cols;
				x3f_raw_data->layers[i].dim[1] = x3f_img->x3_imag.img_rows;
			}
	}

	for (i = 0; i <3; i ++ ) { 
		size = (size_t)x3f_raw_data->layers[i].dim[0] * x3f_raw_data->layers[i].dim[1];
		x3f_raw_data->layers[i].data = malloc( size * sizeof(uint16_t));
		if(x3f_raw_data->layers[i].data == NULL) {
			X3_ERR("MALLOC FAILURE on %d: Size attempted: %llu\n",i,(unsigned long long)size);
			while (--i >= 0) {	/*free the layers already allocated*/
				free(x3f_raw_data->layers[i].data);
				x3f_raw_data->layers[i].data = NULL;
			}
			return -1;
		}
	}
	return 0;
}
/******************************************************************************
* Function Name: deallocate_x3_raw_data
* Purpose:
* Details/Notes:
******************************************************************************/
void deallocate_x3_raw_data (X3_RAW_DATA x3f_raw_data) {
	free(x3f_raw_data.layers[0].data);
	free(x3f_raw_data.layers[1].data);
	free(x3f_raw_data.layers[2].data);
}

/******************************************************************************
* Function Name: extract_layer_v3
* Purpose: This needs to be renamed
* TODO: CLEAN UP
*
* This version is slightly different. It uses the new huff table trick. This table cacualtes data in total len
* of 8 or less. So we don't have to do sign stuff then or mask
*
* The compressed format (all three layers):
* The format is the same as a lot of raws. It stores the
				 The difference of pixel values not the pixel values themselves
				 This allows most numbers to use fewer bits per pixel as most
				 Pixels are similar in value. But we also need to know how big
				 The pixel value will be. So a Huff Table is provied. It seems
				 That this table is special in a few ways. First it seems it's
				 not caculated, but saved in the firmware. Which makes sense,
				 The Camera doesn't need to count all the pixel data before
				 writing. This table also is byte alinged such that you can turn
				 it into a look up table. No tree traversal is required.

				This means the data in the stream looks something like this:
				|Huff encoded size of data| Pixel Delta value | Huff encoded size ...
				So to decode, the largest size from the table needs to be read.
				(This likely is smaller then 8 because otherwise we are wasting
				space. Uncompressed data would be 10, 12, 14 bits each depending
				on the camera. This means the huff table needs to have that many
				enteries. Likely the best size is a table that is close to 4 bits)

				So to solve this, we need the seed (Which is the value to start.
				We need the data stream to read from. We need the layer array to
				store those values. We need to know how much each row is, and how
				many colums there are. With this we can uncompress the layer.

* data_len is the coded length of the layer. data_avail is how many bytes can be read
* from data_stream without leaving the file buffer (the decoder reads a few bytes ahead).
* Returns 0, or -1 when the layer needs more than data_len bytes (corrupt or truncated
* data; the reads still stop at data_avail) or the layer is too small to decode.
******************************************************************************/

static int extract_layer_v3 (	uint16_t seed,
							uint8_t *data_stream,
							int data_len,
							int data_avail,
							X3_RAW_LAYER * x3f_layer,
							HUFF_LUT * huff_lut) {
	/*Renames of values from structs*/
	int rows 			= x3f_layer->dim[1];
	int cols 			= x3f_layer->dim[0];
	int row,col,real_col;
	int cols_pairs		= (x3f_layer->dim[0])/2;
	
	uint16_t *layer 	= x3f_layer->data; 
	uint64_t shifter = 0; /*This is what we hold our data in for our shifts*/
	int32_t decoded_pixels = 0; /*How many pixels we have found so far*/
	int32_t index;
	int32_t bits; /*Since we start with 4 bytes we start with 32 bits*/
	int32_t pix_a;
	int32_t pix_b;
    /*This is a 2x2 grid of pixels. They are kinda like a bayer grid, but not really */
    int32_t pix_a_pair[2];
	int32_t pix_b_pair[2];
	uint32_t h_codedatalen;                      /*How much Data to remove*/
    int32_t h_mask; 
	int32_t h_code;
	int32_t row_mod = 0;
	uint32_t MBL_MASK = ((1 << FAST_HUFF_LUT_SIZE) - 1);

	/*We need to init the "BAYER" grid with the seed value*/
	for (col = 0; col < 2; col++) {
		pix_a_pair[col] = seed;
		pix_b_pair[col] = seed;
	}
	pix_a = seed;
	pix_b = seed;

	if (layer == NULL || data_stream == NULL || cols < 2 || rows < 1 || data_len < 8 || data_avail < data_len) {
		X3_ERR("ERROR: extract_layer: bad layer (%d x %d, %d coded bytes, %d available)\n",cols,rows,data_len,data_avail);
		return -1;
	}

	/*Preload data into the shifter*/
	shifter = 	((uint64_t)data_stream[0]<< 56UL) |  
				((uint64_t)data_stream[1]<< 48UL) | 
				((uint64_t)data_stream[2]<< 40UL) | 
				((uint64_t)data_stream[3]<< 32UL) |
			 	((uint64_t)data_stream[4]<< 24UL) |  
				((uint64_t)data_stream[5]<< 16UL) | 
				((uint64_t)data_stream[6]<< 8UL)  | 
				(uint64_t)(data_stream[7]);

	index = 8; /*The next location to read from*/
 	bits  = 64; /*The number of bits we have*/

	/*We need to go through every pixel in the image that we are expecting to see by rows and cols*/
	for(row = 0; row < rows; row++) {
		/*Each new row has a special case for the first two cols*/
		row_mod = row&1; /*We need to know if we are in an odd or even row*/
		pix_a = pix_a_pair[row_mod];
		pix_b = pix_b_pair[row_mod];
		/******************************************************************
		* We can save some time by doing the first two pixels this way
		******************************************************************/
        UPDATE_BUFFER();
		EXTRACT_PIXEL(h_code,h_codedatalen,h_mask,shifter,huff_lut,bits,FAST_HUFF_LUT_SIZE,MBL_MASK,pix_a);
		/*Second Pixel in the Col Pair****************************************/
        UPDATE_BUFFER();
		EXTRACT_PIXEL(h_code,h_codedatalen,h_mask,shifter,huff_lut,bits,FAST_HUFF_LUT_SIZE,MBL_MASK,pix_b);
		/*Update our Pixel Count*/
		pix_a_pair[row_mod] = pix_a;
		pix_b_pair[row_mod] = pix_b;
		decoded_pixels = decoded_pixels + 2; 
        *(layer+(row*cols))     = pix_a; /*Save the Pixel to the array*/
        *(layer+(row*cols)+1)   = pix_b; /*Save the Pixel to the array*/
		/******************************************************************
		* We now actually do the logic for the rest of the row
		******************************************************************/
		for(col = 1; col < cols_pairs; col++) { /*First Pixel in the Col Pair*/
		/*****************************************************************/
			real_col = (row*cols) + (col * 2);
            UPDATE_BUFFER();
			EXTRACT_PIXEL(h_code,h_codedatalen,h_mask,shifter,huff_lut,bits,FAST_HUFF_LUT_SIZE,MBL_MASK,pix_a);
			/*****************************************************************/
			/*Second Pixel in the Col Pair*/
            UPDATE_BUFFER();
			EXTRACT_PIXEL(h_code,h_codedatalen,h_mask,shifter,huff_lut,bits,FAST_HUFF_LUT_SIZE,MBL_MASK,pix_b);	
			/*Update our Pixel Count******************************************/
			decoded_pixels = decoded_pixels+2; 
            *(layer+real_col)    = pix_a; /*Save the Pixel to the array*/
            *(layer+real_col+1)  = pix_b; /*Save the Pixel to the array*/
		}
	} 
	/*Do some error checking*/
	if(decoded_pixels != (rows * cols)) {
		X3_ERR("Pixels Counts do not Match!. Expected %d, got %d\n",(rows * cols),decoded_pixels);
	}
	/*index counts bytes loaded into the shifter; bits of them are still unused*/
	if((int64_t)index * 8 - bits > (int64_t)data_len * 8) {
		X3_ERR("ERROR: extract_layer: the layer needs more than its %d coded bytes (corrupt or truncated)\n",data_len);
		return -1;
	}
	if(index < data_len) {
		X3_ERR("WARNING: extract_layer: only %d of %d coded bytes used\n",index,data_len);
	}
	return 0;
}

void* extract_single_layer_mt 	(void* vargs) {
	EXTRACT_MT_ARGS* args 		= (EXTRACT_MT_ARGS*) vargs;
	uint8_t *raw_layer_ptr 	    = args->raw_data_buffer;
	int data_len 				= args->data_len;
	uint16_t seed 				= args->seed;
	X3_RAW_LAYER * x3f_layer 	= args->x3f_layer;
	HUFF_LUT * huff_lut 		= args->huff_lut;

	args->status = extract_layer_v3(	seed,
					raw_layer_ptr,
					data_len,
					args->data_avail,
					x3f_layer,
					huff_lut);
	return 0; /*the result is in args->status*/
}


/******************************************************************************
* Function Name: extract_x3_raw_buf
* Purpose:
* Details/Notes: This version is intended to use a pointer to the file data
*					and not a file pointer. Ideally it means we can be a bit
*					faster for something like an image browser where we don't
*					want to always keep loading it from disk, but instead keep
*					a buffer of files are are looking at.
******************************************************************************/
int extract_x3_raw_buf(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory,X3_RAW_DATA* raw_data,X3_CAMF_DATA* x3_camf_data) {
	return extract_x3_raw_buf_mt(raw_file, file_size, x3f_directory, raw_data, x3_camf_data, X3_THREADS_DEFAULT);
}

/*Version of the exported functions and structs. The x3fsak Python package checks it, so a stale library
is refused instead of being called with the wrong arguments.*/
int x3fsak_api_version(void) {
	return X3FSAK_API_VERSION;
}

/*2 thread layout, second thread: args[0] bottom, args[1] middle, args[3] CAMF, in sequence.
  Together they take ~60% of the top layer's time, so the top layer still sets the wall time.*/
static void* extract_lower_layers_camf_mt (void* vargs) {
	EXTRACT_MT_ARGS* args = (EXTRACT_MT_ARGS*) vargs;
	extract_single_layer_mt(&args[0]);
	extract_single_layer_mt(&args[1]);
	extract_camf_mt(&args[3]);
	return 0;
}

/******************************************************************************
* Function Name: extract_x3_raw_buf_mt
* Details/Notes: threads selects the layout (X3_THREADS_1/2/4 in x3fsak.h); other
*					values round down to the nearest of those (<= 1 -> 1, 3 -> 2).
*					Keep single image decodes to a few threads and use the
*					remaining CPUs to decode other images in parallel.
*					file_size is the number of bytes in raw_file: every section
*					and layer is checked against it before anything is read,
*					and the decoders never read past it.
*					Returns 0, or -1 when the file has no supported RAW / CAMF
*					section, a corrupt huffman table, a section or layer that does
*					not fit the file (nothing is decoded then), or when a layer or
*					the CAMF data is corrupt (the output is then incomplete).
******************************************************************************/
int extract_x3_raw_buf_mt(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory,X3_RAW_DATA* raw_data,X3_CAMF_DATA* x3_camf_data, int threads) {
	X3_DICT_IMAGQ *q_header;
	X3_DICT_CAMF *camf_header;
	X3_DIR_ENTRY *imag_entry;
	int i;
	uint64_t layer_start, layer_end, section_end;
	uint64_t layer_pos[3];

	/*Pointers inside the raw_file for the layer data*/
	uint8_t* camf_offset = 0; /*Where the LUT starts in the CAMF*/
	int camf_data_size;

	/*uint8_t huff_lut[256][2]; *//*The Look up table for the code words*/
	HUFF_LUT lut,camf_lut;
	/*Move through the Directories to find our sections*/
	X3_DIRECTORY_INDEX dir_index;
	if (raw_file == NULL || x3f_directory == NULL || raw_data == NULL || x3_camf_data == NULL) {
		X3_ERR("ERROR: extract_x3_raw_buf: NULL argument\n");
		return -1;
	}
	get_dir_entry (x3f_directory, &dir_index);
	if(dir_index.x3_imag_index == X3_DIR_INDEX_NONE || dir_index.x3_camf_index == X3_DIR_INDEX_NONE) {
		X3_ERR("ERROR: extract_x3_raw_buf: no supported RAW (%s) or CAMF (%s) section in this file\n",
				dir_index.x3_imag_index == X3_DIR_INDEX_NONE ? "missing" : "ok",
				dir_index.x3_camf_index == X3_DIR_INDEX_NONE ? "missing" : "ok");
		return -1;
	}

	/*Get our offset and header*/
	imag_entry = &(x3f_directory->entries[dir_index.x3_imag_index]);
	q_header = &(imag_entry->header.x3_imagQ);
	camf_header = &(x3f_directory->entries[dir_index.x3_camf_index].header.x3_camf);
	section_end = (uint64_t)imag_entry->offset + imag_entry->size;
	if (section_end > file_size || imag_entry->size < sizeof(X3_DICT_IMAGQ)) {
		X3_ERR("ERROR: extract_x3_raw_buf: RAW section (offset %u size %u) does not fit the file\n",imag_entry->offset,imag_entry->size);
		return -1;
	}

	/*The layers follow the section header: bottom, middle, top. Each starts on a 16 byte
	boundary (pad 0..15 bytes, 0 if already aligned) and all three must end inside the section*/
	layer_start = (uint64_t)imag_entry->offset + sizeof(X3_DICT_IMAGQ);
	for (i = 0; i < 3; i++) {
		X3_RAW_LAYER *out = &(raw_data->layers[i]);
		layer_end = layer_start + q_header->data_sizes[i];
		if (q_header->data_sizes[i] > INT32_MAX || layer_end > section_end) {
			X3_ERR("ERROR: extract_x3_raw_buf: layer %d (%u bytes) runs past the RAW section\n",i,q_header->data_sizes[i]);
			return -1;
		}
		if (out->data == NULL || out->dim[0] < 2 || out->dim[1] < 1 || (uint64_t)out->dim[0] * out->dim[1] > INT32_MAX) {
			X3_ERR("ERROR: extract_x3_raw_buf: layer %d output is %u x %u\n",i,(unsigned)out->dim[0],(unsigned)out->dim[1]);
			return -1;
		}
		layer_pos[i] = layer_start;
		layer_start = layer_end + (16 - (q_header->data_sizes[i] % 16)) % 16;
	}
	
	/*Populate the huff LUTs from the tables (image, then CAMF). A corrupt table stops here*/
	if(populate_huff_lut_from_table_justified_v2 ((uint8_t*)q_header->huf_table, X3_HUF_ENTRIES(q_header->huf_table), &lut) != 0 ||
	   populate_huff_lut_from_table_justified_v3 ((uint8_t*)(camf_header->x3_camf_v5.huf_table), X3_HUF_ENTRIES(camf_header->x3_camf_v5.huf_table), &camf_lut) != 0) {
		return -1;
	}

	/*Set the CAMF offset info*/
	/*The CamF header is 28 bytes with the following fields:
	CAMF<4bytes> Format<4 bytes> Version<4 bytes> Size<4 bytes> Something weird<8 bytes>
	Then it has a huffman table that is 32 bytes long*/
	if (camf_payload(raw_file, file_size, &(x3f_directory->entries[dir_index.x3_camf_index]), &camf_offset, &camf_data_size) != 0) {
		return -1;
	}

	/*One argument block per job: 0 bottom, 1 middle, 2 top, 3 CAMF. status starts at -1 so
	a job that never ran counts as a failure*/
	EXTRACT_MT_ARGS args[4];
	for(i = 0; i < 3; i++) {
		args[i].raw_data_buffer = raw_file + layer_pos[i];
		args[i].data_len		= (int)q_header->data_sizes[i];
		/*The decoder reads a few bytes ahead of the data it uses: allow it up to the end of the file*/
		args[i].data_avail		= (file_size - layer_pos[i] > INT32_MAX) ? INT32_MAX : (int)(file_size - layer_pos[i]);
		args[i].status			= -1;
		args[i].seed			= q_header->seeds[i];
		args[i].x3f_layer		= &(raw_data->layers[i]);
		args[i].x3_camf_data	= NULL;
		args[i].huff_lut		= &lut;
	}
	args[3].raw_data_buffer	= camf_offset;
	args[3].data_len		= camf_data_size;
	args[3].data_avail		= camf_data_size;	/*extract_camf stops at data_len itself*/
	args[3].status			= -1;
	args[3].seed			= camf_header->x3_camf_v5.seed;
	args[3].x3f_layer		= NULL;
	args[3].x3_camf_data	= x3_camf_data;
	args[3].huff_lut		= &camf_lut;

	#if THREADED
	if(threads >= X3_THREADS_4) {
		/*top | bottom | middle | CAMF*/
		pthread_t tid[4];
		int started[4];
		for(i = 2 ; i >= 0; i--) {
			started[i] = pthread_create( &(tid[i]), NULL, extract_single_layer_mt, (void*) &(args[i])) == 0;
		}
		started[3] = pthread_create( &(tid[3]), NULL, extract_camf_mt, (void*) &(args[3])) == 0;
		for(i = 0; i < 4; i++) {
			if(started[i]) {
				pthread_join(tid[i], NULL);
			} else {	/*could not start a thread: do that job here*/
				X3_ERR("WARNING: extract_x3_raw_buf_mt: thread %d not created, decoding it on the caller\n",i);
				if(i == 3) extract_camf_mt(&args[3]); else extract_single_layer_mt(&args[i]);
			}
		}
	} else if(threads >= X3_THREADS_2) {
		/*top on a new thread, bottom + middle + CAMF on the calling thread (no idle waiting thread)*/
		pthread_t tid;
		int started = pthread_create(&tid, NULL, extract_single_layer_mt, (void*) &(args[2])) == 0;
		extract_lower_layers_camf_mt(args);
		if(started) {
			pthread_join(tid, NULL);
		} else {
			X3_ERR("WARNING: extract_x3_raw_buf_mt: top layer thread not created, decoding it on the caller\n");
			extract_single_layer_mt(&args[2]);
		}
	} else
	#endif
	{
		/*1 thread (or THREADED off): everything on the calling thread*/
		extract_single_layer_mt(&args[2]);
		extract_lower_layers_camf_mt(args);
	}
	for(i = 0; i < 4; i++) {
		if(args[i].status != 0) {
			return -1;	/*a corrupt layer or CAMF stream: the output is not complete*/
		}
	}
	return 0;
}
