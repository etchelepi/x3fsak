/******************************************************************************
* File: x3_print.h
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
******************************************************************************/
#ifndef X3F_PRINT
#define X3F_PRINT

/******************************************************************************
* INCLUDE SECTION
******************************************************************************/
#include "x3_defs.h"
#include "x3_camf.h"
#include "x3fsak.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <fcntl.h>
/* #include <byteswap.h> */
#include <unistd.h>
#include <math.h>
#include <string.h>
/******************************************************************************
* DEFINE SECTION
******************************************************************************/

/******************************************************************************
* Function Headers
******************************************************************************/
void print_x3_header_4_0 (X3F_HEADER_4_0 *file_header);

void print_x3_header (X3_HEADER *file_header);

void print_x3_dir_header (X3_DIRECTORY *x3f_directory);

void img_to_ppm (char* filename,uint16_t *red,uint16_t *green,uint16_t *blue, int rows, int cols);

void byte_to_string (uint8_t num, char* string);

void printf_huffman_tree (uint8_t **huff_lut);

void printf_huffman_table (uint8_t *huff_table, int length , char* start_str);






#endif
