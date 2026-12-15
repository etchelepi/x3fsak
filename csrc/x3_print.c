/******************************************************************************
* File: x3_print.c
*
* purpose: 	We want to have a toolset to print the contents of an X3 file. This
*			Includes things such as the Strcture. The Values of some of the
*			headers. And the Meta-data elements. This is mostly focused for
*			debug and discovery work. As things work, it is better to print
*			contents such as images or large data.
*
* Creation Date:
*
* Engineer: Evan Tchelepi
*
* 	Table Of Contents:
*		
*		Common Print Functions
*
*		Directory Print Functions
*
*   	CAMF Print Functions
*
*		RAW Print Functions
*
******************************************************************************/
#include "x3_print.h"

/*Names of the extended header data types (X3_HEADER ext_data_types)*/
#define EXT_DATA_TYPES 11
static const char* ext_data_type_lut[EXT_DATA_TYPES] = {"Unused Data Slot",
											"Exposure Adjust",
											"Contrast Adjust",
											"Shadow Adjust",
											"Highlight Adjust",
											"Saturation Adjust",
											"Sharpness Adjust",
											"Color Adjust Red",
											"Color Adjust Green",
											"Color Adjust Blue",
											"X3 Fill Light Adjust"};

#include "x3_camf.h"


/******************************************************************************
* Common Print Functions
*******************************************************************************
*
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name: byte_to_string
* Purpose:
* Details/Notes: Takes a int, and an array of chars (Styled like [][]) and fills
* 				them with the binary reprentation of the int.
******************************************************************************/
void byte_to_string (uint8_t num, char* string) {
	int i;
	for(i = 7; i >= 0 ; i--) {
		if(num & (1<<i)) {
			string[7-i] = '1';
		} else {
			string[7-i] = '0';
		}
	}
	string[8] = '\0';
}

/******************************************************************************
* Function Name: print_binary
*
* Purpose: 	This takes a number, the number of bits to print. And where to
*			start printing.
*
* Details/Notes:
******************************************************************************/
void print_binary(uint64_t number, int bit_len, char marker_start, char marker_len) {
	char binary_str[65] = {0};
	int i,print_len;

	if(bit_len > 64) {
		print_len = 64;
	}
	binary_str[print_len] = 0;
	for(i = 0; i < print_len; i++) {
		if( (number & (1UL << i)) != 0 ) {
			binary_str[print_len-i-1] = '1';
		} else {
			binary_str[print_len-i-1] = '0';
		}
	}
	printf("%s\n",binary_str);
	
	/*Now we want to add the market stuff*/
	if(marker_len > 0) { /*If Zero we don't do a marker*/
		/*Fill in empty space*/
		for(i = 0; i < (64 - bit_len); i++) {
			printf(" ");
		}
		/*Fill in the end marker*/
		if(marker_len > 1) {
			for(i = 0; i < (bit_len-(marker_len+marker_start)); i++) {
				printf(" ");
			}
			printf("^");
			/*Add Our Market Connection*/
			for(i = 0; i < marker_len-2; i++) {
				printf("-");
			}
		}
		printf("^\n");
	}
}

/******************************************************************************
* Function Name:
* Purpose:
* Details/Notes:
******************************************************************************/
void printf_huffman_tree (uint8_t **huff_lut){

	
}

/******************************************************************************
* Function Name: printf_huffman_table
* Purpose:
* Details: 	This prints the contents of the: 		x3_dict_entry_info
*			This likely looks like: 
*													uint8_t huf_table[16][2]
*
*			The Reason the length is 16, is because it doesn't make sense to
*			encode more then 16 bits as the data is only 10,12,14 bits 
*			for other datatypes it can be shorter. It terminates early when it
*			sees a zero length entry. That usually means the table is over
*			This function also prints to a string buffer. Which can then be
*			printed by the calling function. Which gives more flexability in
*			formatting.
******************************************************************************/
void printf_huffman_table (uint8_t *huff_table, int length , char* start_str) {
	int i;
	int tmp_cw, tmp_cs; /*Codeword, codesize*/
	char binary_str[64];
	for (i = 0; i < length; i ++ ) {
		tmp_cs = huff_table[2*i];
		tmp_cw = huff_table[(2*i)+1];
		byte_to_string(tmp_cw,(char*)&binary_str);
		if (tmp_cs != 0){
			/*print to how many we have used*/
			printf("%slength:%6d Codeword:%6d   Codesize:%6d (BINARY: %.16s)\n",start_str,i,tmp_cw,tmp_cs,binary_str);
		} else { /*We finished priting the table*/
			break;
		}
	}
}

/******************************************************************************
* Function Name: print_huff_lut
* Purpose:
* Details: 	This prints our lookup table. The lookup table is atleast 256 items
*			but can be even more. The reason is we shift the bits for the code
*			word to the MSB such that we can mask and look up the value
******************************************************************************/
void print_huff_lut (HUFF_LUT *huff_lookup) {
	int i = 0;
	int32_t length = (1<<FAST_HUFF_LUT_SIZE);
	/*Now we are going to loop through and print*/
	printf("Printing the HUFFLUT.Makebiglen is: %d. It might be %d enteries.\n",huff_lookup->max_bit_len,length);
	for(i = 0; i < length; i++) {
		if(huff_lookup->codedata_len[i] != 0) {
			printf("index: %d\tcodelen: %d\tcodemask: 0x%x\tsignmask:0x%x\n",i,	huff_lookup->codedata_len[i],
																				huff_lookup->code_mask[i],
																				huff_lookup->sign_mask[i]);
		}
	}
}

/******************************************************************************
* Function Name:
* Purpose:
* Details/Notes: Inline reverses a byte array
******************************************************************************/
void img_to_ppm (char* filename,uint16_t *red,uint16_t *green,uint16_t *blue, int rows, int cols) {
	char gray[22];
	int gray_len;
	int r,c;
	int rd,grn,bl;
	int mult = 6;
	FILE *OUT_FILE;
	char first_line[30] = "P3\n3328 2240\n65535\n";

	OUT_FILE = fopen( filename , "w" );

	fwrite(&first_line , 1 , sizeof(first_line) ,OUT_FILE );

	for(r = 0; r < rows; r++) {
		for(c = 0; c < cols; c++) {
			rd 	= mult*red[((r*3328)+c)];
			grn = mult*green[((r*3328)+c)];
			bl 	= mult*blue[(((r*2)*6656)+c*2)];
			gray_len = sprintf((char*)&gray,"%d %d %d\n",rd,grn,bl);
			fwrite(&gray , 1 , gray_len ,OUT_FILE );
		}
	}
	fclose(OUT_FILE);
}

/******************************************************************************
* Directory Print Functions
*******************************************************************************
*
*******************************************************************************
******************************************************************************/

/******************************************************************************
* Function Name:
* Purpose:
* Details/Notes:
******************************************************************************/
void print_x3_header (X3_HEADER *file_header){
	X3_HEADER_GENERIC * generic_portion = &file_header->x3_generic;
	printf("\n*******************************************************************************\n");
	printf("Printing the contents of the X3 header\n");
	printf("*******************************************************************************\n");
	printf("\tFile Type ID:      %.4s\n",	generic_portion->file_type_id.array);
	printf("\tFile Type Version: %d.%d\n",	generic_portion->file_format_ver.pair[1],
											generic_portion->file_format_ver.pair[0]);
	printf("*******************************************************************************\n");
	/*Based on the Major Version*/
	switch (generic_portion->file_format_ver.pair[1]) { /*This is the major version*/
		case 2:
			/*print_x3_header_2_0();*/
			break;
		case 3:
			/*print_x3_header_3_0();*/
			break;
		case 4:
			print_x3_header_4_0(&file_header->x3f_4_0);
			break;
	}
	printf("\n*******************************************************************************");
	printf("\nFinished printing X3 header");
	printf("\n*******************************************************************************\n");
}

/******************************************************************************
* Function Name:
* Purpose:
* Details/Notes:
******************************************************************************/
void print_x3_header_4_0 (X3F_HEADER_4_0 *file_header){
	int i;
	printf("\tUnique ID: ");
	for(i = 0; i < 16; i++) {
		printf("%d ",(file_header->unique_id)[i]);
	}
	printf("\n\tUnkown Data: ");
	for(i = 0; i < 16; i++) {
		printf("%d ",(file_header->unkown)[i]);
	}
	printf("\n\tImage_colums: %d\n",(file_header->image_colums));
	printf("\tImage_rows: %d\n",(file_header->image_rows));
	printf("\tRotation: %d\n",(file_header->rotation));
	/*uint8_t white_balance[32];
	printf
	uint8_t ext_data_types[X3_EXT_DATA_SIZE_3_0];
	uint32_t ext_data[X3_EXT_DATA_SIZE_3_0];*/
	printf("\textension_data: \n");
	for(i = 0; i < X3_EXT_DATA_SIZE_3_0; i++) {
		if((file_header->ext_data_types)[i] < EXT_DATA_TYPES && (file_header->ext_data_types)[i] != 0) {
			printf("\t    %-20.20s  %10.2f\n",ext_data_type_lut[((file_header->ext_data_types)[i])],(float)((file_header->ext_data)[i]));
		}
	}

}

/******************************************************************************
* Function Name:	print_x3_dir_header_camf
* Purpose:			prints the camf type header
* Details/Notes:
******************************************************************************/
void print_x3_dir_header_camf (X3_DICT_DATA *x3_entry){
	/*Data section*/
	/*char b_string[12];*/
	char padding_str[20];
	int k;
	/*HUFF_LUT debug_hufflut;*/ /*NOT FOR THE ACTUAL PRINT LOGIC*/
	X3_DICT_CAMF * camf_gen = &(x3_entry->x3_camf); /*Cast it to a camf to make things cleaner*/
	/*Code Section*/
	printf("\n\t    *** Directory CAMF Header *******************");
	printf("\n\t\t    CAMF Version:\t %d",camf_gen->x3_camf_gen.camf_ver);
	switch(camf_gen->x3_camf_gen.camf_ver) {
	case 5 :
		printf("\n\t\t    SIZE: \t%d(bytes)",camf_gen->x3_camf_v5.size);
		printf("\n\t\t    SEED: \t%d",camf_gen->x3_camf_v5.seed);
		for(k = 0; k < 2 ; k++) {
			printf("\n\t\t    Unknown_%d :\t0x%x",k,camf_gen->x3_camf_v5.unknown[k]);
		}
		printf("\n\t\t    CAMF Huff Table:\n");
		snprintf((char*)&padding_str,20,"\t\t\t"); 
		printf_huffman_table ((uint8_t*)camf_gen->x3_camf_v5.huf_table, 10, (char*)&padding_str);
		/*Print all the data from the CAMF*/
		
		/*The Header*/
		
		/*Get the HUFF LUT*/
		/*Pass the lut to the table*/
		printf("\n\tAtempting to populate the HUFLUT for debug\n");
		/*populate_huff_lut_from_table_justified_v3 ((uint8_t *)(camf_gen->x3_camf_v5.huf_table), &debug_hufflut);*/
		/*print_huff_lut(&debug_hufflut);*/
		break;
	case 4 :
	case 3 :
	case 2 :
	case 1 :
	default :
		printf("\n\t\tCAMF version (%d) unsuported. No Metadata will be printed:\n",camf_gen->x3_camf_gen.camf_ver);
	}
}

/******************************************************************************
* Function Name:	print_x3_dir_header_prop
* Purpose:			prints the prop type header
* Details/Notes:
******************************************************************************/
void print_x3_dir_header_prop (X3_DICT_DATA *x3_entry){
	printf("\n\t\tNum Properties:\t%d",x3_entry->x3_prop.num_prop_entries);
	printf("\n\t\tChar Format:\t%d",x3_entry->x3_prop.char_fmt);
	printf("\n\t\tRESERVED:\t%d",x3_entry->x3_prop.RESERVED);
	printf("\n\t\tTotal Length:\t%d",x3_entry->x3_prop.tot_len_chars);
}
/******************************************************************************
* Function Name:	print_x3_dir_header_img
* Purpose:			prints the img type header
* Details/Notes:
******************************************************************************/
void print_x3_dir_header_img (X3_DICT_DATA *x3_entry){
	int k;
	printf("\n\t\tData Type: \t%d",x3_entry->x3_imag.data_type);
	printf("\n\t\tData Format: \t");
	switch(x3_entry->x3_imag.data_fmt) {
		case X3F_UNCOMPRESSED:
			printf("UNCOMPRESSED(%d)",x3_entry->x3_imag.data_fmt); 
			break;
		case X3F_HUFF_DPCM:
			printf("HUFFMAN(%d)",x3_entry->x3_imag.data_fmt); 
			break;
		case X3F_JPEG_FMT:
			printf("JPEG(%d)",x3_entry->x3_imag.data_fmt);
			break;
		case X3F_RAW_FMT:
		case X3F_RAW_FMT_SDQ:
			printf("RAW(%d)",x3_entry->x3_imag.data_fmt);
			printf("\n\t\tBottom:\t%d,%d",x3_entry->x3_imagQ.bottom_dim[0],x3_entry->x3_imagQ.bottom_dim[1]);
			printf("\n\t\tMiddle:\t%d,%d",x3_entry->x3_imagQ.middle_dim[0],x3_entry->x3_imagQ.middle_dim[1]);
			printf("\n\t\tTop:\t%d,%d",x3_entry->x3_imagQ.top_dim[0],x3_entry->x3_imagQ.top_dim[1]);
			for(k = 0; k < 4 ; k++) {
				printf("\n\t\tSEED:\t%d",x3_entry->x3_imagQ.seeds[k]);
			}
			break;
		default:
			printf("UNKNOWN(%d)\n",x3_entry->x3_imag.data_fmt);
	}
	printf("\n\t\tColumns: \t%d",x3_entry->x3_imag.img_cols);
	printf("\n\t\tRows: \t\t%d",x3_entry->x3_imag.img_rows);
	printf("\n\t\tRows Size: \t%d\n",x3_entry->x3_imag.row_size);
}

/******************************************************************************
* Function Name:
* Purpose:	Print the contents of the Directory Header and data headers
* Details/Notes:
******************************************************************************/
void print_x3_dir_header (X3_DIRECTORY *x3f_directory){
	/*Data Section*/
	int j;
	int num_dirs = x3f_directory->num_entries;
	/*char b_string[12];*/
	X3_DICT_DATA *selected_dir;
	/*Code Section*/
	/*The Basic Common Header Information*/
	printf("\n*******************************************************************************\n");
	printf("This is a print of the Directory Structure");
	printf("\n*******************************************************************************\n");
	printf("Directory ID IS:  %.4s\n",			x3f_directory->sec_id.array);
	printf("Directory VER IS: %d.%d\n****\n", 	x3f_directory->sec_ver.pair[1],
												x3f_directory->sec_ver.pair[0]);
	/*Print each possible header section*/
	for(j = 0; j < num_dirs; j++) {
		printf("    *** Directory Entry %2d  ****************************\n",(j+1));
		printf("        SIZE:  \t%d(bytes)\n",x3f_directory->entries[j].size);
		printf("        OFFSET:\t0x%x\n",x3f_directory->entries[j].offset);
		printf("        TYPE:  \t%.4s\n",x3f_directory->entries[j].type.array);

		selected_dir = &(x3f_directory->entries[j].header);
		printf("\t*** Directory Data Header *******************\n");
		printf("\t    Section ID:  %.4s\n",selected_dir->x3_gen.sec_id.array);
		printf("\t    Section VER: %d.%d\t",selected_dir->x3_gen.fmt_ver.pair[1],
											selected_dir->x3_gen.fmt_ver.pair[0]);
		/*All the types of headers*/
		switch(BSWAP_32(selected_dir->x3_imag.sec_id.num)) {
			case X3_DIRECTORY_SECI:
				print_x3_dir_header_img(selected_dir);
				break;
			case X3_DIRECTORY_SECC:
				print_x3_dir_header_camf(selected_dir);
				break;
			case X3_DIRECTORY_SECP:
				print_x3_dir_header_prop(selected_dir);
				break;
			default :
				printf("ERROR: Cound not match: %.4s\n",selected_dir->x3_imag.sec_id.array);
		}
	}
	printf("\n*******************************************************************************\n");
	printf("This the end of the Directory Structure");
	printf("\n*******************************************************************************\n");
}

/******************************************************************************
* CAMF Print Functions
*******************************************************************************
* These print a DECODED CAMF buffer for debugging / discovery. They use the
* bounds checked accessors in x3_camf.c.
*******************************************************************************
******************************************************************************/

/*Print the record name (read from the name offset, not a fixed position)*/
void print_camf_section_header_text(CAMF_HEADER* header) {
	const char* name = camf_rec_name(header);
	printf("\tHeader Info: %-48s\n", name ? name : "<bad name>");
}

/******************************************************************************
* Function Name: print_camf_cmbm_data
*
* Print one matrix element. Formats: 0 int16, 1 uint32, 2 int32, 3 float32,
* 5 uint8, 6 uint16.
******************************************************************************/
void print_camf_cmbm_data (uint8_t* data_ptr, uint32_t format) {
	int16_t  i16;
	uint16_t u16;
	int32_t  i32;
	uint32_t u32;
	float    f32;

	switch (format) {
		case CAMF_FMT_INT16 :
			memcpy(&i16, data_ptr, 2);
			printf("% 8d", i16);
			break;
		case CAMF_FMT_UINT32 :
			memcpy(&u32, data_ptr, 4);
			printf("%8u", u32);
			break;
		case CAMF_FMT_INT32 :
			memcpy(&i32, data_ptr, 4);
			printf("%8d", i32);
			break;
		case CAMF_FMT_FLOAT32 :
			memcpy(&f32, data_ptr, 4);
			printf("%12.6g", f32);
			break;
		case CAMF_FMT_UINT8 :
			printf("%4u", data_ptr[0]);
			break;
		case CAMF_FMT_UINT16 :
			memcpy(&u16, data_ptr, 2);
			printf("%8u", u16);
			break;
		default:
			printf("Type %u not known\n", format);
	}
}

/******************************************************************************
* Function Name: print_camf_cmbm
*
* Print a CMbM: format, every dimension (listed order = memory order, with the
* logical axis index and name), then the elements with a line break at the
* end of the last dimension and a blank line at the end of the one before.
******************************************************************************/
void print_camf_cmbm(CAMF_HEADER* header) {
	CAMF_CMBM_INFO info;
	const uint8_t* data;
	uint32_t i, last, row_len, plane_len;
	int32_t status = camf_cmbm_info(header, &info);

	if (status != CAMF_OK) {
		printf("\tInvalid CMbM record (error %d)\n", status);
		return;
	}
	data = (const uint8_t*)header + info.data_offset;
	printf("\tFormat %u, %u bytes per element, %u elements (%u bytes) at offset 0x%x\n",
			info.format, info.elem_size, info.num_elements, info.data_bytes, info.data_offset);
	for (i = 0; i < info.num_dims; i++) {
		printf("\t\tDim %u: %6u elements, axis %u, name \"%s\"\n", i, info.dims[i].size, info.dims[i].axis, info.dims[i].name);
	}
	last      = (info.num_dims > 0) ? info.num_dims - 1 : 0;
	row_len   = (info.num_dims > 0 && info.dims[last].size > 0) ? info.dims[last].size : 1;
	plane_len = (info.num_dims > 1) ? row_len * info.dims[last - 1].size : 0;
	printf("\n\t\t");
	for (i = 0; i < info.num_elements; i++) {
		print_camf_cmbm_data((uint8_t*)data + (uint64_t)i * info.elem_size, info.format);
		if ((i + 1) % row_len == 0 && i + 1 < info.num_elements) {
			printf("\n%s\t\t", (plane_len && (i + 1) % plane_len == 0) ? "\n" : "");
		}
	}
	printf("\n");
}

/*Print a CMbT, indenting each line of the text*/
void print_camf_cmbt(CAMF_HEADER* header) {
	uint32_t len = 0, i;
	const char* text = camf_cmbt_text(header, &len);

	if (text == NULL) {
		printf("\tInvalid CMbT record\n");
		return;
	}
	printf("\tData (%u bytes):\n\t\t", len);
	for (i = 0; i < len; i++) {
		putchar(text[i]);
		if (text[i] == '\n') {
			printf("\t\t");
		}
	}
	printf("\n");
}

/******************************************************************************
* Function Name: print_camf_cmbp
*
* A CMbP is a list of name / value string pairs. The values are often the
* name of another record (WhiteBalanceGains: Sunlight = SunlightWBGain), a
* number stored as text, or empty (IncludeBlocks).
******************************************************************************/
void print_camf_cmbp(CAMF_HEADER* header) {
	int32_t count = camf_cmbp_count(header);
	int32_t i;
	const char *name, *value;

	if (count < 0) {
		printf("\tInvalid CMbP record (error %d)\n", count);
		return;
	}
	printf("\t%d properties\n", count);
	printf("\t***********************************************************************\n");
	for (i = 0; i < count; i++) {
		if (camf_cmbp_get(header, (uint32_t)i, &name, &value) != CAMF_OK) {
			printf("\t<bad entry %d>\n", i);
		} else if (value[0] != '\0') {
			printf("\t%-40s = %s\n", name, value);
		} else {
			printf("\t%s\n", name);
		}
	}
	printf("\t***********************************************************************\n");
}

/******************************************************************************
* Function Name: print_camf_tag
*
* Print one record of any type. Returns the record size (offset to the next).
******************************************************************************/
int print_camf_tag(CAMF_HEADER* header) {
	int next_tag = 0; /*Return where we should look for the next tag*/

	printf("START TAG[%4.4s] VERSION:0x%08x SIZE:%8u NAME@:%4u DATA@:%4u\n",
													(char*)header->camf_tag.array,
													header->type.num,
													header->end_offset.num,
													header->hdr_offset.num,
													header->data_offset.num);

	print_camf_section_header_text(header);
	printf("\t***********************************************************************\n");
	switch (header->camf_tag.num) {
		case CMbT :
			print_camf_cmbt(header);
			break;
		case CMbM :
			print_camf_cmbm(header);
			break;
		case CMbP :
			print_camf_cmbp(header);
			break;
		default:
			printf("Unknown Type\n");
	}
	next_tag = header->end_offset.num;
	printf("END TAG: 0x%x\n",next_tag);
	return next_tag;
}

/******************************************************************************
* Function Name: print_camf_indices
*
* Print every record whose offset is in `table` (see camf_get_indices).
* Offsets that do not point at a valid record are reported and skipped.
******************************************************************************/
void print_camf_indices(uint8_t* buffer, long int buffer_size, uint32_t* table, uint32_t table_size) {
	uint32_t i;
	CAMF_HEADER* cur_header;
	for (i = 0; i < table_size; i++) {
		printf("*******************************************************************************\n");
		cur_header = camf_rec_at(buffer, (uint64_t)buffer_size, table[i]);
		if (cur_header == NULL) {
			printf("No valid CAMF record at offset 0x%x\n", table[i]);
			continue;
		}
		print_camf_tag(cur_header);
	}
}
