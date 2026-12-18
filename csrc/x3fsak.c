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

/******************************************************************************
*******************************************************************************
* Split decode: every CPU on one image (extract_x3_raw_buf_split)
*******************************************************************************
*******************************************************************************
* A layer is one Huffman coded stream of pixel differences, so it can't be cut
* at known places. But the code resynchronises: a decoder started at any bit
* lands on the true symbol boundaries after a few symbols (at most ~131 seen on
* Quattro files). So each stream (the three layers and CAMF) is cut into byte
* ranges ("chunks"), and a pool of threads works through them:
*
*  decode        A job decodes the symbols that start inside its chunk, keeping
*                the differences (it doesn't know where in the image it is) and
*                the bit positions of its first SPLIT_SYNC_MAX symbols.
*  sync          As soon as chunk j is decoded and chunk j-1 is right (chunk 0
*                starts at the real start), chunk j-1 decodes on from its end
*                until it reaches a symbol start chunk j also saw: from there
*                chunk j is right too. That numbers chunk j-1's pixels, gives
*                its row starts (the first two pixels of a row continue from the
*                row two above) and the pixels before chunk j.
*  add up        Chunk j-1 is then added up into the layer (each pixel is the
*                one two to its left plus its difference; CAMF: the byte before
*                plus its difference), by preference on the thread that decoded
*                it while the differences are still in that CPU's cache. The
*                buffers are reused, so the differences don't make a round trip
*                through main memory, and the output is written once.
*
* The result is bit-identical to extract_layer_v3 / extract_camf. If anything
* doesn't line up (no resync, a corrupt stream, too few symbols) that stream is
* decoded again the normal way, which also gives the normal error handling.
******************************************************************************/
#define SPLIT_SYNC_MAX		4096	/*symbol starts a chunk records for the sync*/
#define SPLIT_FIX_MAX		65536	/*symbols the sync may decode past a chunk's end*/
#define SPLIT_MIN_CHUNK		(64*1024)	/*bytes: smaller chunks cost more than they save*/
#ifndef SPLIT_CHUNK_BYTES
#define SPLIT_CHUNK_BYTES	(128*1024)	/*coded bytes per chunk: its differences fit a CPU's L2 cache*/
#endif
#define SPLIT_CHUNKS_PER_THREAD	3	/*and at least this many chunks per thread*/
#define SPLIT_MAX_THREADS	256

/*A difference buffer. Each thread keeps the ones it is done with and reuses them*/
typedef struct split_buf {
	struct split_buf *next;
	uint16_t *deltas;
	int64_t cap;
	int64_t starts[SPLIT_SYNC_MAX];	/*bit positions of the chunk's first symbols*/
} SPLIT_BUF;

/*The bulk decode's table: len[code] is the symbol's length in bits (code and data, 0: not a code), and
  the difference is ((the symbol's last bits) & mask + add) mod 2^16, with ma = mask << 16 | add. A short
  symbol (all in the code) has mask 0 and add its value; a long one has its data bits mask, and add
  0 (positive) or -mask (negative). Branch free: the long/short test mispredicts too often*/
typedef struct split_lut {
	uint8_t len[1 << FAST_HUFF_LUT_SIZE];
	uint32_t ma[1 << FAST_HUFF_LUT_SIZE];
} SPLIT_LUT;

static void split_lut_build (const HUFF_LUT *lut, SPLIT_LUT *f) {
	int i;
	for (i = 0; i < (1 << FAST_HUFF_LUT_SIZE); i++) {
		int len = lut->codedata_len[i];
		uint32_t mask = 0, add;
		if (len <= FAST_HUFF_LUT_SIZE) {
			add = (uint16_t)lut->code_mask[i];
		} else {
			mask = (uint32_t)lut->code_mask[i];
			add = lut->sign_mask[i] ? 0 : (uint16_t)(0u - mask);
		}
		f->len[i] = (uint8_t)len;
		f->ma[i] = (mask << 16) | add;
	}
}

#define SPLIT_SYM_MAX	23	/*longest symbol: 8 bit code + 15 data bits (huff_lut_build)*/

/*8 bytes, big endian (compilers make this one load and a byte swap)*/
static inline uint64_t split_load64 (const uint8_t *p) {
	return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
	       ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) | ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}

enum { SC_TODO, SC_DECODING, SC_DECODED, SC_READY, SC_ADDING, SC_DONE };

typedef struct split_chunk {
	const uint8_t *stream;		/*the layer's coded data*/
	int data_avail;				/*bytes readable from stream*/
	int64_t start_bit, end_bit;	/*decode the symbols that start in [start_bit, end_bit)*/
	const HUFF_LUT *lut;
	const SPLIT_LUT *flut;		/*for the bulk*/
	int layer;
	int last;					/*the stream's last chunk*/
	uint16_t dsum;				/*CAMF: the sum of all its differences (mod 2^16)*/
	SPLIT_BUF *buf;				/*the differences, while the chunk has them*/
	int64_t count;				/*differences in buf*/
	int nstarts;
	int64_t end_pos;			/*the first symbol start at or past end_bit*/
	int status;					/*0 ok, -1 corrupt or out of memory*/
	int64_t first;				/*first good symbol (after the sync)*/
	int64_t a, b;				/*the layer's pixels [a, b) are differences first, first + 1, ...*/
	uint16_t cur[2];			/*pixel values before a in a's row, by column parity*/
	int state;					/*SC_..., changed under the lock*/
	int owner;					/*the thread that decoded it*/
} SPLIT_CHUNK;

typedef struct split_reader {
	const uint8_t *stream;
	int data_avail;
	int32_t index;
	int32_t bits;
	uint64_t shifter;
} SPLIT_READER;

static void split_reader_init (SPLIT_READER *r, const uint8_t *stream, int data_avail, int64_t bit_pos) {
	r->stream = stream;
	r->data_avail = data_avail;
	r->index = (int32_t)(bit_pos >> 3);
	r->bits = 0;
	r->shifter = 0;
	{
		const uint8_t *data_stream = stream;
		int32_t index = r->index, bits = r->bits;
		uint64_t shifter = r->shifter;
		UPDATE_BUFFER();
		r->index = index; r->bits = bits; r->shifter = shifter;
	}
	r->bits -= (int32_t)(bit_pos & 7);	/*drop the bits before bit_pos*/
}

/*Bit position of the next symbol*/
#define SPLIT_POS(index, bits)	((int64_t)(index) * 8 - (bits))

/*Decode one symbol at the reader: returns 0 and the difference, or -1 for a code that isn't in the table*/
static inline int split_symbol (const HUFF_LUT *lut, uint64_t shifter, int32_t *bits, uint16_t *delta) {
	uint32_t code = (uint32_t)(shifter >> (*bits - FAST_HUFF_LUT_SIZE)) & ((1u << FAST_HUFF_LUT_SIZE) - 1);
	int32_t len = lut->codedata_len[code];
	int32_t mask, d;
	if (len == 0) {
		return -1;
	}
	*bits -= len;
	if (len <= FAST_HUFF_LUT_SIZE) {
		*delta = (uint16_t)lut->code_mask[code];
	} else {
		mask = lut->code_mask[code];
		d = (int32_t)((shifter >> *bits) & (uint32_t)mask);
		*delta = (uint16_t)(lut->sign_mask[code] ? d : 0 - (mask - d));
	}
	return 0;
}

/*Room for at least n more differences in the chunk. Returns 0, or -1 when out of memory*/
static int split_reserve (SPLIT_CHUNK *c, int64_t n) {
	SPLIT_BUF *b = c->buf;
	if (b->cap - c->count < n) {
		int64_t cap = b->cap + b->cap / 2 + n;
		uint16_t *p = realloc(b->deltas, (size_t)cap * sizeof(uint16_t));
		if (p == NULL) {
			return -1;
		}
		b->deltas = p;
		b->cap = cap;
	}
	return 0;
}

static int split_push (SPLIT_CHUNK *c, uint16_t delta) {
	if (split_reserve(c, 1) != 0) {
		return -1;
	}
	c->buf->deltas[c->count++] = delta;
	return 0;
}

#define SPLIT_BLOCK 4096	/*symbols decoded between buffer room checks (even)*/

/*Decoding a chunk: the symbols that start in it, in three parts:
  1. the first SPLIT_SYNC_MAX symbols, recording where each starts (for the sync)
  2. the bulk: no per symbol bookkeeping and no branch that depends on the data, see SPLIT_BULK
  3. the last few symbols, with the exact end test*/

/*Part 2's bit buffer: bb holds cnt (>= 56 after a refill) bits, the stream's bits [P*8 - cnt, P*8). The
  refill has no branch (F. Giesen's method); then two symbols (2 x SPLIT_SYM_MAX <= 56 bits). Both start
  inside the chunk while P*8 + 2*SPLIT_SYM_MAX <= end_bit, and the load stays in the data while
  P + 8 <= data_avail: so it runs while P <= Pmax*/
typedef struct split_bulk {
	const uint8_t *s;
	const SPLIT_LUT *f;
	int64_t P, Pmax;
	uint64_t bb;
	int cnt;
} SPLIT_BULK;

/*Part 1. Returns 1 when part 2 follows (*pos: the next symbol), else 0 (done, c->status is the result)*/
static int split_decode_start (SPLIT_CHUNK *c, int64_t *next) {
	const uint8_t *data_stream = c->stream;
	const HUFF_LUT *lut = c->lut;
	int data_avail = c->data_avail;
	int64_t end_bit = c->end_bit;
	int64_t *starts = c->buf->starts;
	SPLIT_READER r;
	int32_t index, bits;
	uint64_t shifter;
	int64_t pos;
	uint16_t delta;

	split_reader_init(&r, c->stream, c->data_avail, c->start_bit);
	index = r.index; bits = r.bits; shifter = r.shifter;
	c->status = -1;
	c->count = 0;
	c->nstarts = 0;
	if (split_reserve(c, SPLIT_SYNC_MAX) != 0) {
		return 0;
	}
	while (c->nstarts < SPLIT_SYNC_MAX) {
		UPDATE_BUFFER();
		pos = SPLIT_POS(index, bits);
		if (pos >= end_bit) {
			c->end_pos = pos;
			c->status = 0;
			return 0;
		}
		if (split_symbol(lut, shifter, &bits, &delta) != 0) {
			if (c->start_bit == 0) {
				return 0;	/*the first chunk starts at a real symbol: corrupt*/
			}
			/*Not a code: this chain of symbols is off the real one (a table that doesn't use every code,
			  like CAMF's). Start again one bit on. On the real chain this is corruption, which the sync
			  then finds*/
			c->nstarts = 0;
			c->count = 0;
			split_reader_init(&r, c->stream, c->data_avail, pos + 1);
			index = r.index; bits = r.bits; shifter = r.shifter;
			continue;
		}
		starts[c->nstarts++] = pos;
		c->buf->deltas[c->count++] = delta;
	}
	*next = SPLIT_POS(index, bits);
	return 1;
}

/*Part 2 set up at bit pos. Returns 0 when the chunk is too short for it*/
static int split_bulk_init (SPLIT_CHUNK *c, int64_t pos, SPLIT_BULK *B) {
	B->s = c->stream;
	B->f = c->flut;
	B->Pmax = (c->end_bit - 2 * SPLIT_SYM_MAX) >> 3;
	if (B->Pmax > (int64_t)c->data_avail - 8) {
		B->Pmax = (int64_t)c->data_avail - 8;
	}
	B->P = pos >> 3;
	if (B->P + 7 > B->Pmax) {
		return 0;
	}
	B->bb = split_load64(B->s + B->P) << (pos & 7);
	B->P += 7;
	B->cnt = 56 - (int)(pos & 7);
	return 1;
}

/*One symbol from bit buffer bb: its length to l (0: not a code), its difference to dst*/
#define SPLIT_BULK_SYMBOL(bb, f, l, dst) { \
		uint32_t code_ = (uint32_t)((bb) >> (64 - FAST_HUFF_LUT_SIZE)); \
		uint32_t ma_ = (f)->ma[code_]; \
		l = (f)->len[code_]; \
		dst = (uint16_t)((((uint32_t)((bb) >> ((64 - (l)) & 63))) & (ma_ >> 16)) + ma_); \
		bb <<= (l); }

#define SPLIT_BULK_REFILL(B) { \
		(B).bb |= split_load64((B).s + (B).P) >> (B).cnt; \
		(B).P += (63 - (B).cnt) >> 3; \
		(B).cnt |= 56; }

/*Part 2, one chunk: until it is done. Returns the next symbol's position, or -1 when out of memory. At a
  symbol that isn't a code it stops at the start of that block of symbols: part 3 then decodes the rest
  exactly*/
static int64_t split_bulk_one (SPLIT_CHUNK *c, SPLIT_BULK *B) {
	SPLIT_BULK b = *B;
	while (b.P <= b.Pmax) {
		int64_t n, block_pos = b.P * 8 - b.cnt;
		uint16_t *d;
		int bad = 0;
		if (split_reserve(c, SPLIT_BLOCK) != 0) {
			return -1;
		}
		d = c->buf->deltas + c->count;
		for (n = 0; n < SPLIT_BLOCK && b.P <= b.Pmax; n += 2) {
			int l1, l2;
			SPLIT_BULK_REFILL(b);
			SPLIT_BULK_SYMBOL(b.bb, b.f, l1, d[n]);
			SPLIT_BULK_SYMBOL(b.bb, b.f, l2, d[n + 1]);
			b.cnt -= l1 + l2;
			if (l1 == 0 || l2 == 0) {
				bad = 1;
				break;
			}
		}
		if (bad) {
			return block_pos;
		}
		c->count += n;
	}
	return b.P * 8 - b.cnt;
}

/*Part 3: from bit pos to the chunk's end, exactly*/
static void split_decode_end (SPLIT_CHUNK *c, int64_t pos) {
	const uint8_t *data_stream = c->stream;
	const HUFF_LUT *lut = c->lut;
	int data_avail = c->data_avail;
	int64_t end_bit = c->end_bit;
	SPLIT_READER r;
	int32_t index, bits;
	uint64_t shifter;
	uint16_t delta;

	split_reader_init(&r, c->stream, c->data_avail, pos);
	index = r.index; bits = r.bits; shifter = r.shifter;
	for (;;) {
		UPDATE_BUFFER();
		pos = SPLIT_POS(index, bits);
		if (pos >= end_bit) {
			break;
		}
		if (split_symbol(lut, shifter, &bits, &delta) != 0) {
			if (c->last) {
				break;	/*the stream ends here (CAMF: after the payload). Enough symbols before? see split_advance*/
			}
			return;		/*not a code of this table: corrupt (or the fallback will say)*/
		}
		if (split_push(c, delta) != 0) {
			return;
		}
	}
	c->end_pos = pos;
	c->status = 0;
}

/*Decode chunk c*/
static void split_decode_chunk (SPLIT_CHUNK *c) {
	SPLIT_BULK B;
	int64_t pos;
	if (!split_decode_start(c, &pos)) {
		return;
	}
	if (split_bulk_init(c, pos, &B)) {
		pos = split_bulk_one(c, &B);
		if (pos < 0) {
			return;		/*out of memory: status -1*/
		}
	}
	split_decode_end(c, pos);
}

/*Sync: chunk prev is right; decode on from its end until a symbol start of next. Returns 0, or -1*/
static int split_sync (SPLIT_CHUNK *prev, SPLIT_CHUNK *next) {
	const uint8_t *data_stream = prev->stream;
	int data_avail = prev->data_avail;
	const int64_t *starts = next->buf->starts;
	SPLIT_READER r;
	int32_t index, bits;
	uint64_t shifter;
	int64_t pos = prev->end_pos;
	int k = 0, fixed = 0;
	uint16_t delta;

	split_reader_init(&r, prev->stream, prev->data_avail, pos);
	index = r.index; bits = r.bits; shifter = r.shifter;
	for (;;) {
		while (k < next->nstarts && starts[k] < pos) {
			k++;
		}
		if (k == next->nstarts || fixed > SPLIT_FIX_MAX) {
			return -1;	/*no resync inside what next recorded*/
		}
		if (starts[k] == pos) {
			next->first = k;
			return 0;
		}
		UPDATE_BUFFER();
		if (split_symbol(prev->lut, shifter, &bits, &delta) != 0 || split_push(prev, delta) != 0) {
			return -1;
		}
		prev->dsum = (uint16_t)(prev->dsum + delta);
		fixed++;
		pos = SPLIT_POS(index, bits);
	}
}

/*A layer being split: its chunks and output*/
typedef struct split_layer {
	X3_RAW_LAYER *out;
	uint16_t seed;
	int nchunks;
	SPLIT_CHUNK *chunks;
	int front;					/*chunks before it are synced and numbered*/
	int status;					/*0 split, 1 decoded whole, -1 the split failed (decode it whole after)*/
	int64_t need;				/*pixels*/
	uint16_t *row_start;		/*rows x 2: the finished first two pixels of each row*/
	uint8_t *bytes;				/*CAMF: its output (each byte is the one before plus its difference)*/
} SPLIT_LAYER;

/*The whole split decode*/
typedef struct split_ctx {
	SPLIT_LAYER layers[4];		/*bottom, middle, top, CAMF*/
	EXTRACT_MT_ARGS *whole[4];	/*whole streams (CAMF, layers too small to split): taken first*/
	int nwhole, next_whole;
	SPLIT_CHUNK **jobs;			/*chunks, in decode order*/
	int njobs, next_job;
	SPLIT_CHUNK **ready;		/*chunks that can be added up, oldest first*/
	int ready_head, ready_tail;
	int outstanding;			/*whole streams and chunks not finished*/
	int64_t cap0;				/*first size of a difference buffer*/
	SPLIT_LUT flut, camf_flut;
	SPLIT_BUF *spare[SPLIT_MAX_THREADS];	/*each thread's buffers, only it uses them*/
	#if THREADED
	pthread_mutex_t lock;
	pthread_cond_t cond;
	#endif
} SPLIT_CTX;

typedef struct split_warg {
	SPLIT_CTX *ctx;
	int id;
} SPLIT_WARG;

static void split_buf_put (SPLIT_CTX *ctx, int id, SPLIT_CHUNK *c) {
	if (c->buf != NULL) {
		c->buf->next = ctx->spare[id];
		ctx->spare[id] = c->buf;
		c->buf = NULL;
	}
}

static SPLIT_BUF* split_buf_get (SPLIT_CTX *ctx, int id) {
	SPLIT_BUF *b = ctx->spare[id];
	if (b != NULL) {
		ctx->spare[id] = b->next;
		return b;
	}
	b = malloc(sizeof(SPLIT_BUF));
	if (b == NULL) {
		return NULL;
	}
	b->cap = ctx->cap0;
	b->deltas = malloc((size_t)b->cap * sizeof(uint16_t));
	if (b->deltas == NULL) {
		b->cap = 0;
	}
	return b;
}

/*Under the lock: the split of layer L failed. Drop its chunks that wait (the rest are dropped as
  they finish), the layer is decoded whole after*/
static void split_fail_layer (SPLIT_CTX *ctx, SPLIT_LAYER *L, int id) {
	int j;
	L->status = -1;
	for (j = 0; j < L->nchunks; j++) {
		SPLIT_CHUNK *c = &L->chunks[j];
		if (c->state == SC_DECODED || c->state == SC_READY) {
			split_buf_put(ctx, id, c);
			c->state = SC_DONE;
			ctx->outstanding--;
		}
	}
}

/*Under the lock: chunk c of L is synced, so its pixels [a, b) are known. Work out the row starts in
  it and the pixels before the next chunk, and mark it ready*/
static void split_finish_chunk (SPLIT_CTX *ctx, SPLIT_LAYER *L, int j) {
	SPLIT_CHUNK *c = &L->chunks[j];
	int64_t cols = L->bytes != NULL ? 1 : L->out->dim[0];
	int64_t a = c->a, b = c->a + (c->count - c->first), r, s, i;
	const uint16_t *d = c->buf->deltas + c->first - a;	/*d[g]: the difference of pixel g*/
	uint16_t cur[2] = {0, 0};
	int k;
	if (b > L->need) b = L->need;
	if (a > b) a = b;
	c->b = b;
	if (L->bytes != NULL) {	/*CAMF: the next chunk starts from this one's last byte*/
		if (j + 1 < L->nchunks) {	/*not the last chunk: all its differences after first count*/
			uint16_t v = (uint16_t)(c->cur[0] + c->dsum);
			for (i = 0; i < c->first; i++) {
				v = (uint16_t)(v - c->buf->deltas[i]);
			}
			L->chunks[j + 1].cur[0] = v;
		}
		c->state = SC_READY;
		ctx->ready[ctx->ready_tail++] = c;
		return;
	}
	for (r = a / cols; r * cols < b; r++) {
		for (k = 0; k < 2; k++) {
			int64_t g = r * cols + k;
			if (g >= a && g < b) {
				uint16_t above = r < 2 ? L->seed : L->row_start[2*(r - 2) + k];
				L->row_start[2*r + k] = (uint16_t)(above + d[g]);
			}
		}
	}
	/*the last pixel of each column parity before b, in b - 1's row*/
	if (b > a) {
		r = (b - 1) / cols;
		s = r * cols;
		for (k = 0; k < 2; k++) {
			uint16_t v;
			if (s + k >= b) {
				continue;
			}
			if (s + k >= a) {
				v = L->row_start[2*r + k];
				i = s + k + 2;
			} else {
				v = c->cur[k];
				i = a + ((a ^ k) & 1);
			}
			for (; i < b; i += 2) {
				v = (uint16_t)(v + d[i]);
			}
			cur[k] = v;
		}
	} else {
		cur[0] = c->cur[0];
		cur[1] = c->cur[1];
	}
	if (j + 1 < L->nchunks) {
		L->chunks[j + 1].cur[0] = cur[0];
		L->chunks[j + 1].cur[1] = cur[1];
	}
	c->state = SC_READY;
	ctx->ready[ctx->ready_tail++] = c;
}

/*Under the lock, after a chunk of L is decoded: sync and number the chunks that can be*/
static void split_advance (SPLIT_CTX *ctx, SPLIT_LAYER *L, int id) {
	while (L->status == 0 && L->front < L->nchunks && L->chunks[L->front].state == SC_DECODED) {
		int f = L->front;
		SPLIT_CHUNK *c = &L->chunks[f];
		if (c->status != 0) {
			split_fail_layer(ctx, L, id);
			return;
		}
		if (f == 0) {
			c->first = 0;
			c->a = 0;
		} else {
			SPLIT_CHUNK *p = &L->chunks[f - 1];
			if (split_sync(p, c) != 0) {
				split_fail_layer(ctx, L, id);
				return;
			}
			c->a = p->a + (p->count - p->first);
			split_finish_chunk(ctx, L, f - 1);
		}
		if (f == L->nchunks - 1) {
			/*Too few symbols, or the last pixel's code runs past the layer's data (it is the last symbol
			  decoded, and the decode stopped past the end): truncated or corrupt, let the normal decoder
			  report it. With more symbols than pixels, the last pixel ends where a later symbol starts,
			  inside the data.*/
			int64_t total = c->a + (c->count - c->first);
			if (total < L->need || (total == L->need && c->end_pos > c->end_bit)) {
				split_fail_layer(ctx, L, id);
				return;
			}
			split_finish_chunk(ctx, L, f);
		}
		L->front++;
	}
}

/*Add up chunk c into the layer: each pixel is the one two to its left (or the row start) plus its
  difference. The output is written once*/
static void split_add_chunk (SPLIT_LAYER *L, SPLIT_CHUNK *ch) {
	int64_t cols;
	const uint16_t *src = ch->buf->deltas + ch->first;
	int64_t g = ch->a, b = ch->b;
	uint16_t p0 = ch->cur[0], p1 = ch->cur[1];
	if (L->bytes != NULL) {	/*CAMF*/
		for (; g < b; g++) {
			p0 = (uint16_t)(p0 + *src++);
			L->bytes[g] = (uint8_t)p0;
		}
		return;
	}
	cols = L->out->dim[0];
	while (g < b) {
		int64_t r = g / cols;
		int c = (int)(g - r * cols);
		int end = (b - r * cols < cols) ? (int)(b - r * cols) : (int)cols;
		uint16_t *row = L->out->data + r * cols;
		if (c == 0) {
			p0 = row[0] = L->row_start[2*r];
			src++;
			c = 1;
		}
		if (c == 1 && c < end) {
			p1 = row[1] = L->row_start[2*r + 1];
			src++;
			c = 2;
		}
		if ((c & 1) && c < end) {
			p1 = (uint16_t)(p1 + *src++);
			row[c++] = p1;
		}
		for (; c + 1 < end; c += 2) {
			p0 = (uint16_t)(p0 + src[0]);
			p1 = (uint16_t)(p1 + src[1]);
			src += 2;
			row[c] = p0;
			row[c + 1] = p1;
		}
		if (c < end) {
			p0 = (uint16_t)(p0 + *src++);
			row[c] = p0;
		}
		g = r * cols + end;
	}
}

static void split_lock (SPLIT_CTX *ctx) {
	#if THREADED
	pthread_mutex_lock(&ctx->lock);
	#else
	(void)ctx;
	#endif
}

static void split_unlock (SPLIT_CTX *ctx) {
	#if THREADED
	pthread_mutex_unlock(&ctx->lock);
	#else
	(void)ctx;
	#endif
}

static void split_wake (SPLIT_CTX *ctx) {
	#if THREADED
	pthread_cond_broadcast(&ctx->cond);
	#else
	(void)ctx;
	#endif
}

/*Under the lock: chunk c was decoded (or failed)*/
static void split_decoded (SPLIT_CTX *ctx, SPLIT_CHUNK *c, int id) {
	SPLIT_LAYER *L = &ctx->layers[c->layer];
	c->state = SC_DECODED;
	if (L->status != 0) {
		split_buf_put(ctx, id, c);
		c->state = SC_DONE;
		if (--ctx->outstanding == 0) {
			split_wake(ctx);
		}
	} else {
		int before = ctx->ready_tail;
		split_advance(ctx, L, id);
		if (ctx->ready_tail != before || L->status != 0) {
			split_wake(ctx);
		}
	}
}

/*A worker: the caller and threads - 1 more. Work, best first: a chunk it decoded that is ready to add
  up (its differences are still in this CPU's cache), a whole stream, a chunk to decode, any chunk
  ready to add up. Until all is done*/
static void* split_worker (void *varg) {
	SPLIT_WARG *w = (SPLIT_WARG*)varg;
	SPLIT_CTX *ctx = w->ctx;
	int id = w->id;
	split_lock(ctx);
	for (;;) {
		SPLIT_CHUNK *c = NULL;
		int i;
		while (ctx->ready_head < ctx->ready_tail && ctx->ready[ctx->ready_head]->state != SC_READY) {
			ctx->ready_head++;
		}
		for (i = ctx->ready_head; i < ctx->ready_tail; i++) {
			if (ctx->ready[i]->state == SC_READY && ctx->ready[i]->owner == id) {
				c = ctx->ready[i];
				break;
			}
		}
		if (c == NULL && ctx->next_whole < ctx->nwhole) {
			EXTRACT_MT_ARGS *a = ctx->whole[ctx->next_whole++];
			split_unlock(ctx);
			if (a->x3_camf_data != NULL) {
				extract_camf_mt(a);
			} else {
				extract_single_layer_mt(a);
			}
			split_lock(ctx);
			if (--ctx->outstanding == 0) {
				split_wake(ctx);
			}
			continue;
		}
		if (c == NULL && ctx->next_job < ctx->njobs) {
			c = ctx->jobs[ctx->next_job++];
			if (ctx->layers[c->layer].status != 0) {	/*the stream failed: nothing to do*/
				c->state = SC_DONE;
				if (--ctx->outstanding == 0) {
					split_wake(ctx);
				}
				continue;
			}
			c->state = SC_DECODING;
			c->owner = id;
			split_unlock(ctx);
			c->status = -1;
			c->buf = split_buf_get(ctx, id);
			if (c->buf != NULL && c->buf->cap != 0) {
				split_decode_chunk(c);
				if (ctx->layers[c->layer].bytes != NULL && c->status == 0) {	/*CAMF: sum the differences here, not under the lock*/
					const uint16_t *d = c->buf->deltas;
					uint16_t sum = 0;
					int64_t g;
					for (g = 0; g < c->count; g++) {
						sum = (uint16_t)(sum + d[g]);
					}
					c->dsum = sum;
				}
			}
			split_lock(ctx);
			split_decoded(ctx, c, id);
			continue;
		}
		if (c == NULL && ctx->ready_head < ctx->ready_tail) {
			c = ctx->ready[ctx->ready_head++];	/*the head is READY (see above)*/
		}
		if (c != NULL) {
			c->state = SC_ADDING;
			split_unlock(ctx);
			split_add_chunk(&ctx->layers[c->layer], c);
			split_buf_put(ctx, id, c);
			split_lock(ctx);
			c->state = SC_DONE;
			if (--ctx->outstanding == 0) {
				split_wake(ctx);
			}
			continue;
		}
		if (ctx->outstanding == 0) {
			break;
		}
		#if THREADED
		pthread_cond_wait(&ctx->cond, &ctx->lock);
		#else
		break;	/*can't happen: one worker always has work until all is done*/
		#endif
	}
	split_unlock(ctx);
	while (ctx->spare[id] != NULL) {	/*this thread's buffers: freed here, in parallel*/
		SPLIT_BUF *b = ctx->spare[id];
		ctx->spare[id] = b->next;
		free(b->deltas);
		free(b);
	}
	return 0;
}

/******************************************************************************
* Function Name: extract_x3_raw_buf_split
* Details/Notes: See x3fsak.h. threads <= 2 uses extract_x3_raw_buf_mt (whose
*					2 thread layout is already the fastest for 2).
******************************************************************************/
int extract_x3_raw_buf_split(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY *x3f_directory, X3_RAW_DATA* raw_data, X3_CAMF_DATA* x3_camf_data, int threads) {
	X3_DICT_IMAGQ *q_header;
	X3_DICT_CAMF *camf_header;
	X3_DIR_ENTRY *imag_entry;
	X3_DIRECTORY_INDEX dir_index;
	HUFF_LUT lut, camf_lut;
	EXTRACT_MT_ARGS args[4];
	SPLIT_CTX *ctx;
	SPLIT_WARG warg[SPLIT_MAX_THREADS];
	uint64_t layer_start, layer_end, section_end, total_bytes = 0;
	uint8_t *camf_offset = 0;
	int camf_data_size;
	int i, j, njobs, budget, status = 0;
	#if THREADED
	pthread_t tid[SPLIT_MAX_THREADS];
	int started[SPLIT_MAX_THREADS];
	#endif

	if (threads <= X3_THREADS_2) {
		return extract_x3_raw_buf_mt(raw_file, file_size, x3f_directory, raw_data, x3_camf_data, threads);
	}
	if (threads > SPLIT_MAX_THREADS) {
		threads = SPLIT_MAX_THREADS;
	}
	if (raw_file == NULL || x3f_directory == NULL || raw_data == NULL || x3_camf_data == NULL) {
		X3_ERR("ERROR: extract_x3_raw_buf_split: NULL argument\n");
		return -1;
	}
	/*The same checks as extract_x3_raw_buf_mt*/
	get_dir_entry (x3f_directory, &dir_index);
	if (dir_index.x3_imag_index == X3_DIR_INDEX_NONE || dir_index.x3_camf_index == X3_DIR_INDEX_NONE) {
		X3_ERR("ERROR: extract_x3_raw_buf_split: no supported RAW or CAMF section in this file\n");
		return -1;
	}
	imag_entry  = &(x3f_directory->entries[dir_index.x3_imag_index]);
	q_header    = &(imag_entry->header.x3_imagQ);
	camf_header = &(x3f_directory->entries[dir_index.x3_camf_index].header.x3_camf);
	section_end = (uint64_t)imag_entry->offset + imag_entry->size;
	if (section_end > file_size || imag_entry->size < sizeof(X3_DICT_IMAGQ)) {
		X3_ERR("ERROR: extract_x3_raw_buf_split: RAW section does not fit the file\n");
		return -1;
	}
	layer_start = (uint64_t)imag_entry->offset + sizeof(X3_DICT_IMAGQ);
	for (i = 0; i < 3; i++) {
		X3_RAW_LAYER *out = &(raw_data->layers[i]);
		layer_end = layer_start + q_header->data_sizes[i];
		if (q_header->data_sizes[i] > INT32_MAX || layer_end > section_end) {
			X3_ERR("ERROR: extract_x3_raw_buf_split: layer %d runs past the RAW section\n",i);
			return -1;
		}
		if (out->data == NULL || out->dim[0] < 2 || out->dim[1] < 1 || (uint64_t)out->dim[0] * out->dim[1] > INT32_MAX) {
			X3_ERR("ERROR: extract_x3_raw_buf_split: layer %d output is %u x %u\n",i,(unsigned)out->dim[0],(unsigned)out->dim[1]);
			return -1;
		}
		args[i].raw_data_buffer = raw_file + layer_start;
		args[i].data_len        = (int)q_header->data_sizes[i];
		args[i].data_avail      = (file_size - layer_start > INT32_MAX) ? INT32_MAX : (int)(file_size - layer_start);
		args[i].status          = -1;
		args[i].seed            = q_header->seeds[i];
		args[i].x3f_layer       = out;
		args[i].x3_camf_data    = NULL;
		args[i].huff_lut        = &lut;
		total_bytes += q_header->data_sizes[i];
		layer_start = layer_end + (16 - (q_header->data_sizes[i] % 16)) % 16;
	}
	if (populate_huff_lut_from_table_justified_v2 ((uint8_t*)q_header->huf_table, X3_HUF_ENTRIES(q_header->huf_table), &lut) != 0 ||
	    populate_huff_lut_from_table_justified_v3 ((uint8_t*)(camf_header->x3_camf_v5.huf_table), X3_HUF_ENTRIES(camf_header->x3_camf_v5.huf_table), &camf_lut) != 0) {
		return -1;
	}
	if (camf_payload(raw_file, file_size, &(x3f_directory->entries[dir_index.x3_camf_index]), &camf_offset, &camf_data_size) != 0) {
		return -1;
	}
	args[3].raw_data_buffer = camf_offset;
	args[3].data_len        = camf_data_size;
	args[3].data_avail      = camf_data_size;
	args[3].status          = -1;
	args[3].seed            = camf_header->x3_camf_v5.seed;
	args[3].x3f_layer       = NULL;
	args[3].x3_camf_data    = x3_camf_data;
	args[3].huff_lut        = &camf_lut;

	ctx = calloc(1, sizeof(SPLIT_CTX));
	if (ctx == NULL) {
		return extract_x3_raw_buf_mt(raw_file, file_size, x3f_directory, raw_data, x3_camf_data, X3_THREADS_2);
	}
	/*Cut each stream (layers, CAMF) into chunks of about SPLIT_CHUNK_BYTES, and at least
	  SPLIT_CHUNKS_PER_THREAD per thread in proportion to its coded size. A stream left in one piece is a
	  whole-stream job (and is marked done: the fallback skips it)*/
	total_bytes += (uint64_t)args[3].data_len;
	budget = threads * SPLIT_CHUNKS_PER_THREAD;
	njobs = 0;
	for (i = 0; i < 4; i++) {
		SPLIT_LAYER *L = &ctx->layers[i];
		int64_t len = args[i].data_len, est;
		int n = (int)((len * budget + (int64_t)total_bytes / 2) / (int64_t)total_bytes);
		if (n < len / SPLIT_CHUNK_BYTES) n = (int)(len / SPLIT_CHUNK_BYTES);
		if (n > len / SPLIT_MIN_CHUNK) n = (int)(len / SPLIT_MIN_CHUNK);
		if (i < 3) {
			L->out  = args[i].x3f_layer;
			L->seed = (uint16_t)args[i].seed;
			L->need = (int64_t)L->out->dim[0] * L->out->dim[1];
			if (L->out->dim[0] % 2 != 0) n = 1;	/*odd widths: not split (none known)*/
		} else {
			L->bytes = x3_camf_data->data;
			L->need = x3_camf_data->data_size;
			if (L->bytes == NULL || L->need < 1) n = 1;	/*extract_camf gives the error*/
		}
		if (n > 1) {
			L->chunks = calloc((size_t)n, sizeof(SPLIT_CHUNK));
			if (i < 3) {
				L->row_start = malloc((size_t)L->out->dim[1] * 2 * sizeof(uint16_t));
			}
		}
		if (n <= 1 || L->chunks == NULL || (i < 3 && L->row_start == NULL)) {
			ctx->whole[ctx->nwhole++] = &args[i];
			L->status = 1;	/*decoded whole*/
			continue;
		}
		L->nchunks = n;
		est = L->need / n + L->need / n / 4 + 65536;	/*one chunk's share and some, grows if needed*/
		if (est > ctx->cap0) ctx->cap0 = est;
		njobs += n;
	}
	ctx->jobs = malloc((size_t)(njobs + 1) * sizeof(SPLIT_CHUNK*));
	ctx->ready = malloc((size_t)(njobs + 1) * sizeof(SPLIT_CHUNK*));
	if (ctx->jobs == NULL || ctx->ready == NULL) {
		for (i = 0; i < 4; i++) {	/*decode the split streams whole too*/
			if (ctx->layers[i].status == 0) {
				ctx->whole[ctx->nwhole++] = &args[i];
				ctx->layers[i].status = 1;
			}
		}
		njobs = 0;
	}
	ctx->njobs = 0;
	for (i = 0; i < 4; i++) {
		int s = (i + 3) % 4;	/*CAMF's chunks first*/
		SPLIT_LAYER *L = &ctx->layers[s];
		int64_t len = args[s].data_len;
		if (L->status != 0) {
			continue;
		}
		for (j = 0; j < L->nchunks; j++) {
			SPLIT_CHUNK *c = &L->chunks[j];
			c->stream     = args[s].raw_data_buffer;
			c->data_avail = args[s].data_avail;
			c->start_bit  = (len * j / L->nchunks) * 8;
			c->end_bit    = (j == L->nchunks - 1) ? len * 8 : (len * (j + 1) / L->nchunks) * 8;
			c->lut        = s < 3 ? &lut : &camf_lut;
			c->flut       = s < 3 ? &ctx->flut : &ctx->camf_flut;
			c->layer      = s;
			c->last       = j == L->nchunks - 1;
			ctx->jobs[ctx->njobs++] = c;
		}
		L->chunks[0].cur[0] = (uint16_t)args[s].seed;	/*CAMF: the byte before the first*/
	}
	split_lut_build(&camf_lut, &ctx->camf_flut);
	split_lut_build(&lut, &ctx->flut);
	ctx->outstanding = ctx->nwhole + ctx->njobs;

	#if THREADED
	pthread_mutex_init(&ctx->lock, NULL);
	pthread_cond_init(&ctx->cond, NULL);
	for (i = 1; i < threads; i++) {
		warg[i].ctx = ctx;
		warg[i].id = i;
		started[i] = pthread_create(&tid[i], NULL, split_worker, &warg[i]) == 0;	/*if one fails, the others take its jobs*/
	}
	#endif
	warg[0].ctx = ctx;
	warg[0].id = 0;
	split_worker(&warg[0]);
	#if THREADED
	for (i = 1; i < threads; i++) {
		if (started[i]) {
			pthread_join(tid[i], NULL);
		}
	}
	pthread_cond_destroy(&ctx->cond);
	pthread_mutex_destroy(&ctx->lock);
	#endif

	for (i = 0; i < 4; i++) {
		SPLIT_LAYER *L = &ctx->layers[i];
		if (L->status < 0) {
			X3_ERR("WARNING: extract_x3_raw_buf_split: stream %d did not split cleanly, decoding it in one piece\n",i);
			if (i == 3) {
				extract_camf_mt(&args[3]);
			} else {
				extract_single_layer_mt(&args[i]);
			}
		}
		if (L->status != 0) {
			status |= args[i].status;	/*decoded whole: its own status*/
		}
		free(L->chunks);
		free(L->row_start);
	}
	for (i = 0; i < threads; i++) {
		while (ctx->spare[i] != NULL) {
			SPLIT_BUF *b = ctx->spare[i];
			ctx->spare[i] = b->next;
			free(b->deltas);
			free(b);
		}
	}
	free(ctx->jobs);
	free(ctx->ready);
	free(ctx);
	return status != 0 ? -1 : 0;
}
