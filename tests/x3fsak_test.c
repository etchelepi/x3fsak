
#include "x3fsak.h"
#include "x3_print.h"
#include <time.h>

#define NUM_INTERATIONS 1

#define PRINT_HEADER


#define TEST_MEMORY_VERSION

/*Build with -DWRITE_FILES to also write camf.txt and test_mem.ppm (img_to_ppm is sized for the
  sd Quattro H: 3328 x 2240 lower layers) into the current folder.*/
/******************************************************************************
* Function Name: Main
* Purpose: This is the Main function for testing libx3fsak
* Date: 2/17/2019
* Author: Evan Tchelepi
******************************************************************************/
int main (int argc, char** argv) {
	int i;
	clock_t start,end;
	float seconds;
	FILE* fp;
	char filename[256] = "test.X3F";
	int size,num_read;
	uint8_t* file_buffer; /*The entire file stored in this buffer*/
	char print_buffer[20];
	/*X3F Required Data Types*/


#ifdef TEST_MEMORY_VERSION
	/*For the pointer only version*/
	X3_DICT_DATA *q_header_buf;
	X3_DICT_CAMF *camf_header_buf;
	X3_HEADER* x3f_header_buf;
	X3_DIRECTORY x3f_directory_buf;
	X3_RAW_DATA x3f_raw_data_buf;
	X3_CAMF_DATA x3f_cam_data_buf;
#endif

	printf("Directory Header Size: %lu\n",(unsigned long)sizeof(X3_HEADER));
	printf("Dictionary Header Size: %lu\n",(unsigned long)sizeof(X3_DIRECTORY));

	/*Parse the arguments to get a filename*/
	for (i = 1; i < argc; i++) {
		printf("Arguments passed are: %s\n",argv[i]);
		if (i == 1) {
			snprintf(filename, sizeof(filename), "%s", argv[i]);
			printf("%s\n",filename);
		}
	}

	/*Open the test File and get the info we need*/
	fp = fopen(filename,"rb");
	if (fp == NULL) {
		fprintf(stderr, "cannot open %s\n", filename);
		return 1;
	}
	fseek(fp, 0L, SEEK_END);
	size = ftell(fp);
	printf("%s is %d bytes\n",filename,size);
	#ifdef TEST_MEMORY_VERSION
		printf("Saving buffer\n");
		file_buffer = malloc(sizeof(uint8_t)*size);
		fseek (fp,0,SEEK_SET);
		num_read = fread(file_buffer,sizeof(uint8_t),size,fp);
		if(num_read != size) {
			fprintf(stderr, "FAILED TO READ %d of %d\n",num_read,size);
			return 1;
		}
		fseek(fp, 0L, SEEK_SET);
	#endif


#ifdef TEST_MEMORY_VERSION
	printf("Testing in Memory Version\n");
	x3f_header_buf = extract_x3_header_buf(file_buffer);
	if (extract_x3_dictionary_buf(file_buffer,size,&x3f_directory_buf) != 0) {
		fprintf(stderr, "%s: not a readable X3F directory\n", filename);
		return 1;
	}

	/*Find where each directory we want is*/
	X3_DIRECTORY_INDEX dir_index;
	get_dir_entry (&x3f_directory_buf, &dir_index);
	q_header_buf    = (X3_DICT_DATA*)&(x3f_directory_buf.entries[dir_index.x3_imag_index].header);
	camf_header_buf = (X3_DICT_CAMF*)&(x3f_directory_buf.entries[dir_index.x3_camf_index].header);
	/*Set the buffers*/
	if (allocate_x3_raw_data (q_header_buf, &x3f_raw_data_buf,ST_QUATTRO) != 0) {
		fprintf(stderr, "out of memory\n");
		return 1;
	}
	allocate_x3_camf_data (camf_header_buf, &x3f_cam_data_buf);
			
	/*We now do all the MEMORY only versions of everything*/
	printf("Extracting Data\n");
	int status = 0;
	start = clock();
	for(i = 0; i < NUM_INTERATIONS; i++) {
		status |= extract_x3_raw_buf (file_buffer,(uint64_t)size,&x3f_directory_buf,&x3f_raw_data_buf,&x3f_cam_data_buf);
	}
	end = clock();
	if (status != 0) {
		fprintf(stderr, "%s: decode failed (truncated or corrupt file)\n", filename);
		return 1;
	}
#ifdef WRITE_FILES
	int m,n;
	FILE *tfp;
	tfp = fopen("camf.txt","w+");

	/*This is saving it to disk so we can review it*/
	for(m = 0; m < (x3f_cam_data_buf.data_size/160); m++) {
		for(n = 0; n < 160; n++) {
			fprintf(tfp,"%c",x3f_cam_data_buf.data[(m*160)+n]);
		}
		/*fprintf(tfp,"\n");*/
	}
	fclose(tfp);
#endif
	
	seconds = (float)(end - start) / CLOCKS_PER_SEC;
	printf("Using a buffer took %5f sec\n",seconds/NUM_INTERATIONS);
#endif



#ifdef PRINT_HEADER
	snprintf((char*)&print_buffer,16,"\t\t"); 

	#ifdef TEST_MEMORY_VERSION
		print_x3_header(x3f_header_buf);
		print_x3_dir_header(&x3f_directory_buf);
		printf_huffman_table ((uint8_t*)q_header_buf->x3_imagQ.huf_table,16,(char*)&print_buffer);
		printf("\t\t%s\n",print_buffer);
	#endif
#endif

fclose(fp);
#ifdef TEST_MEMORY_VERSION
	free(file_buffer);
#endif

#ifdef WRITE_FILES

	#ifdef TEST_MEMORY_VERSION
		img_to_ppm ("test_mem.ppm" ,x3f_raw_data_buf.layers[0].data,x3f_raw_data_buf.layers[1].data,x3f_raw_data_buf.layers[2].data,2240,3328);
	#endif


#endif
	printf("PASS: %s decoded\n", filename);
	return 0;
}
