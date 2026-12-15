
#include "x3fsak.h"
#include "x3_print.h"

/******************************************************************************
* Function Name: Main
* Purpose: This is the Main function for testing libx3fsak
* Date: 2/17/2019
* Author: Evan Tchelepi
******************************************************************************/
int main (int argc, char** argv) {
	int i;
	FILE* fp;
	char filename[256] = "test.X3F";

	X3_HEADER x3f_header;
	X3_HEADER *x3f_header_ptr = &x3f_header;
	X3_DIRECTORY x3f_directory;
	for (i = 1; i < argc; i++) {
		printf("Arguments passed are: %s\n",argv[i]);
		if (i == 1) {
			snprintf(filename, sizeof(filename), "%s", argv[i]);
			printf("%s\n",filename);
		}
	}
	/*Open the test File and print its header and directory (the FILE* versions of the functions)*/
	fp = fopen(filename,"rb");
	if (fp == NULL) {
		fprintf(stderr, "cannot open %s\n", filename);
		return 1;
	}
	extract_x3_header(fp,&x3f_header);
	extract_x3_dictionary(fp,&x3f_directory);
	print_x3_header(x3f_header_ptr);
	print_x3_dir_header(&x3f_directory);

	fclose(fp);
	return 0;
}
