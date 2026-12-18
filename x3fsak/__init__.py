#!/usr/bin/python3
"""x3fsak: ctypes wrapper for libx3fsak (the X3F Swiss Army Knife C library).

	lib = ImgSet()                                   # finds libx3fsak, see find_lib()
	bottom, middle, top, camf = lib.extract_raw_data(np.fromfile(path, dtype=np.uint8))
	# or lib.extract_raw_data_fast(...): the same result, decoded on every CPU
	wb = lib.get_camf_matrix(camf, "SunlightWBGain")
"""
import ctypes
import os
import sys
from ctypes import (POINTER, Structure, Union, byref, c_char, c_int, c_uint8, c_uint16, c_uint32,
					c_uint64, c_void_p)

import numpy as np

# #############################################################################
# Finding libx3fsak. The first of these wins:
#   1. ImgSet(lib_path=...)
#   2. the X3FSAK_LIB environment variable (the full path of the DLL / .so)
#   3. this package's folder (csrc/makefile builds the library here)
# #############################################################################
LIB_ENV_VAR		= "X3FSAK_LIB"
# Must match X3FSAK_API_VERSION in csrc/x3fsak.h (the argument lists below are written for it)
X3FSAK_API_VERSION	= 3
FAST_DEFAULT_THREADS	= 16	# extract_raw_data_fast's default cap (see there)
LIB_NAME		= {"win32": "libx3fsak.dll", "darwin": "libx3fsak.dylib"}.get(sys.platform, "libx3fsak.so")
_HERE			= os.path.dirname(os.path.abspath(__file__))


def find_lib(lib_path=None):
	"""Return the path of libx3fsak to load (see the search order above)."""
	explicit = lib_path or os.environ.get(LIB_ENV_VAR)
	if explicit:
		if not os.path.isfile(explicit):
			raise FileNotFoundError("libx3fsak not found at %s (from %s)" % (explicit, "lib_path" if lib_path else LIB_ENV_VAR))
		return explicit
	tried = [os.path.join(_HERE, LIB_NAME)]
	for path in tried:
		if os.path.isfile(path):
			return path
	raise FileNotFoundError("%s not found. Looked in:\n  %s\nBuild it (make in csrc/), or set %s to its full path."
							% (LIB_NAME, "\n  ".join(tried), LIB_ENV_VAR))


X3F_RAW_FMT 				= 39

UINT8_4  					= c_uint8  * 4
UINT8_16 					= c_uint8  * 16
UINT8_20 					= c_uint8  * 20
UINT8_32 					= c_uint8  * 32


UINT16_2 					= c_uint16 * 2
UINT16_4 					= c_uint16 * 4

UINT32_2 					= c_uint32 * 2
UINT32_3 					= c_uint32 * 3

UINT8_EXT_DATA_SIZE_2_1 	= c_uint8 * 32
UINT32_EXT_DATA_SIZE_2_1 	= c_uint32 * 32

UINT8_EXT_DATA_SIZE_3_0 	= c_uint8 * 64
UINT32_EXT_DATA_SIZE_3_0 	= c_uint32 * 64




#This is a union for ints
class INT_32_CHAR(Union):
	_fields_ = [	("array",UINT8_4),
					("pair",UINT16_2),
					("num", c_uint32)]


# The CTYPES Header Defintions
class X3_HEADER_GENERIC(Structure):
	_fields_ = [	("file_type_id",INT_32_CHAR),
					("file_format_ver",INT_32_CHAR)]

class X3F_HEADER_2_0(Structure):
	_fields_ = [	("file_type_id",INT_32_CHAR),
					("file_format_ver",INT_32_CHAR),
					("unique_id",UINT8_16),
					("markbits",c_uint32),
					("image_colums",c_uint32),
					("image_rows",c_uint32),
					("rotation",c_uint32)]

class X3F_HEADER_2_1(Structure):
	_fields_ = [	("file_type_id",INT_32_CHAR),
					("file_format_ver",INT_32_CHAR),
					("unique_id",UINT8_16),
					("markbits",c_uint32),
					("image_colums",c_uint32),
					("image_rows",c_uint32),
					("rotation",c_uint32),
					("white_balance",UINT8_32),
					("ext_data_types",UINT8_EXT_DATA_SIZE_2_1),
					("ext_data",UINT32_EXT_DATA_SIZE_2_1)]

class X3F_HEADER_4_0(Structure):
	_fields_ = [	("file_type_id",INT_32_CHAR),
					("file_format_ver",INT_32_CHAR),
					("unique_id",UINT8_16),
					("unkown",UINT8_16),
					("image_colums",c_uint32),
					("image_rows",c_uint32),
					("rotation",c_uint32),
					("ext_data_types",UINT8_EXT_DATA_SIZE_3_0),
					("ext_data",UINT32_EXT_DATA_SIZE_3_0)]

class X3_HEADER(Union):
	_fields_ = [	("x3_generic",X3_HEADER_GENERIC),
					("x3f_2_0",X3F_HEADER_2_0),
					("x3f_2_1",X3F_HEADER_2_1),
					("x3f_4_0",X3F_HEADER_4_0)]
 
# The CTYPES dictionary Defintions
class X3_DICT_PROP(Structure):
	_fields_ = [	("sec_id",INT_32_CHAR),
					("prop_list_fmt_ver",INT_32_CHAR),
					("num_prop_entries",c_uint32),
					("char_fmt",c_uint32),
					("RESERVED",c_uint32),
					("tot_len_chars",c_uint32)]

class X3_DICT_CAMF_GEN(Structure):
	_fields_ = [	("sec_id",INT_32_CHAR),
					("camf_list_fmt_ver",INT_32_CHAR),
					("camf_ver",c_uint32),
					("header_data",c_uint32)]

class X3_DICT_CAMF_V5(Structure):
	_fields_ = [	("sec_id",INT_32_CHAR),
					("prop_list_fmt_ver",INT_32_CHAR),
					("camf_ver",c_uint32),
					("size",c_uint32),
					("seed",c_uint32),
					("unknown",UINT32_2),
					("huf_table",UINT8_20)]

class X3_DICT_CAMF(Union):
	_fields_ = [	("x3_camf_gen",X3_DICT_CAMF_GEN),
					("x3_camf_v5",X3_DICT_CAMF_V5)]

class X3_DICT_IMAG(Structure):
	_fields_ = [	("sec_id",INT_32_CHAR),
					("img_fmt_ver",INT_32_CHAR),
					("data_type",c_uint32),
					("data_fmt",c_uint32),
					("img_cols",c_uint32),
					("img_rows",c_uint32),
					("row_size",c_uint32)]

class X3_DICT_IMAGQ(Structure):
	_fields_ = [	("sec_id",INT_32_CHAR),
					("img_fmt_ver",INT_32_CHAR),
					("data_type",c_uint32),
					("data_fmt",c_uint32),
					("img_cols",c_uint32),
					("img_rows",c_uint32),
					("row_size",c_uint32),
					("bottom_dim",UINT16_2),
					("middle_dim",UINT16_2),
					("top_dim",UINT16_2),
					("seeds",UINT16_4),
					("huf_table",UINT8_32),
					("unknown",c_uint32),
					("data_sizes",UINT32_3)]


#typedef union x3_dict_entry_info {
#	X3_DICT_GEN  x3_gen;
#	X3_DICT_PROP x3_prop;
#	X3_DICT_CAMF x3_camf;
#	X3_DICT_IMAG x3_imag;
#	X3_DICT_IMAGQ x3_imagQ;
#} X3_DICT_DATA;


class X3_DICT_DATA(Union):
	_fields_ = [	("x3_prop",X3_DICT_PROP),
					("x3_camf",X3_DICT_CAMF),
					("x3_imag",X3_DICT_IMAG),
					("x3_imagQ",X3_DICT_IMAGQ)]

# Directory Entry

class X3_DIR_ENTRY(Structure):
	_fields_ = [	("offset",c_uint32),
					("size",c_uint32),
					("type",UINT8_4),
					("header",X3_DICT_DATA)]

X3_DIR_ENTRY_MAX_NUM = X3_DIR_ENTRY * 10

class X3_DIRECTORY(Structure):
	_fields_ = [	("sec_id",INT_32_CHAR),
					("sec_ver",INT_32_CHAR),
					("num_entries",c_uint32),
					("entries",X3_DIR_ENTRY_MAX_NUM)]


# Datatypes (For the layers)

class X3_RAW_LAYER(Structure):
	_fields_ = [	("dim",UINT16_2),
					("data",POINTER(c_uint8))]

X3_RAW_LAYERS = X3_RAW_LAYER * 3
class X3_RAW_DATA(Structure):
	_fields_ = [	("layers",X3_RAW_LAYERS)]

class X3_CAMF_DATA(Structure):
	_fields_ = [	("data_size",c_uint32),
					("data",POINTER(c_uint8))]

#Matches X3_DIRECTORY_INDEX in x3_defs.h. get_dir_entry sets an index to 0xFF when the section is missing
class X3_DIRECTORY_INDEX(Structure):
	_fields_ = [	("x3_prop_index",c_uint8),
					("x3_camf_index",c_uint8),
					("x3_imag_index",c_uint8)]


# Datatypes (For the Metadata)

class CAMF_HEADER(Structure):
	_fields_ = [	("camf_tag",INT_32_CHAR),
                    ("type",INT_32_CHAR),
                    ("end_offset",INT_32_CHAR),
                    ("hdr_offset",INT_32_CHAR),
                    ("data_offset",INT_32_CHAR),
					("id_string",c_char)]

# Camf Section headers
class CAMF_CMBT_HEADER(Structure):
	_fields_ = [	("length",INT_32_CHAR),
					("text",POINTER(c_uint8))]



class CAMF_CMBM_DIM_HDR(Structure):
	_fields_ = [	("dim_size",INT_32_CHAR),
					("dim_id_off",INT_32_CHAR),
					("dim",INT_32_CHAR)]

CAMF_CMBM_DIM_HDR_SIZE_3	= CAMF_CMBM_DIM_HDR * 3

class CAMF_CMBM_HEADER(Structure):
	_fields_ = [	("format",INT_32_CHAR),
					("num_dim",INT_32_CHAR),
					("data_off",INT_32_CHAR),
					("dims",CAMF_CMBM_DIM_HDR_SIZE_3)]



#Matches x3_camf.h. ele_table is a C flexible array member (inline, num_ele long), so it is
#declared with length 0 here: index it through ctypes.cast to a longer array type.
class CAMF_CMBP_ELE(Structure):
	_fields_ = [	("name_offset",INT_32_CHAR),	#relative to record + strings_base
					("value_offset",INT_32_CHAR)]	#relative to record + strings_base

class CAMF_CMBP_HEADER(Structure):
	_fields_ = [	("num_ele",INT_32_CHAR),
					("strings_base",INT_32_CHAR),	#relative to the record
					("ele_table",CAMF_CMBP_ELE * 0)]

class CAMF_DATA_HDR(Union):
	_fields_ = [	("cmbt_hdr",CAMF_CMBT_HEADER),
					("cmbm_hdr",CAMF_CMBM_HEADER),
					("cmbp_hdr",CAMF_CMBP_HEADER)]


class CAMF_SEC(Structure):
	_fields_ = [ 	("sec_size",INT_32_CHAR),
					("camf_hdr",POINTER(CAMF_HEADER)),
					("camf_data_hdr",POINTER(CAMF_DATA_HDR))]


#End the external datatype definitions

# #############################################################################
# This is our Img Object. It has all the functions for extracting and operating
# On a X3i X3f image file.
# #############################################################################
class ImgSet(object):
	"""Python wrapper for libx3fsak: extracts the RAW layers and CAMF metadata of an X3F."""
	# #########################################################################
	# Required Init function for class.
	# lib_path: libx3fsak to load. None searches for it, see find_lib().
	# #########################################################################
	def __init__(self, lib_path=None):
		self.lib_path = find_lib(lib_path)
		clib = ctypes.CDLL(self.lib_path)
		# A library built from older sources takes different arguments: calling it could crash
		get_version = getattr(clib, "x3fsak_api_version", None)
		version = get_version() if get_version is not None else 1
		if version != X3FSAK_API_VERSION:
			raise ImportError("%s has API version %d, this x3fsak needs %d: rebuild it (make in csrc/)"
							  % (self.lib_path, version, X3FSAK_API_VERSION))

		# Setup our functions
		# X3_HEADER* extract_x3_header_buf (uint8_t* buf);
		self.__extract_x3_header_buf = clib.extract_x3_header_buf
		self.__extract_x3_header_buf.argtypes = [POINTER(c_uint8)]
		self.__extract_x3_header_buf.restype = POINTER(X3_HEADER)
		# int extract_x3_dictionary_buf (uint8_t* buf, uint64_t buf_size, X3_DIRECTORY *x3f_directory);  0 or -1
		self.__extract_x3_dictionary_buf = clib.extract_x3_dictionary_buf
		self.__extract_x3_dictionary_buf.argtypes = [POINTER(c_uint8),c_uint64,POINTER(X3_DIRECTORY)]
		self.__extract_x3_dictionary_buf.restype = c_int
		# int extract_x3_raw_buf_mt(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY*, X3_RAW_DATA*, X3_CAMF_DATA*, int threads);  0 or -1
		# threads: 1 = all on the calling thread (best for batch: one image per CPU),
		#          2 = top layer | bottom + middle + CAMF (default, as fast as 4 for one image), 4 = one per job
		self.__extract_x3_raw_buf_mt = clib.extract_x3_raw_buf_mt
		self.__extract_x3_raw_buf_mt.argtypes = [POINTER(c_uint8),c_uint64,POINTER(X3_DIRECTORY),POINTER(X3_RAW_DATA),POINTER(X3_CAMF_DATA),c_int]
		self.__extract_x3_raw_buf_mt.restype = c_int
		# int extract_x3_raw_buf_split(same arguments as _mt);  0 or -1
		# threads: any number; each layer's Huffman stream is cut into pieces decoded in parallel
		self.__extract_x3_raw_buf_split = clib.extract_x3_raw_buf_split
		self.__extract_x3_raw_buf_split.argtypes = self.__extract_x3_raw_buf_mt.argtypes
		self.__extract_x3_raw_buf_split.restype = c_int
		#######################################################################
		# Functions that are only for use within the class
		# void get_dir_entry (X3_DIRECTORY *x3f_directory, X3_DIRECTORY_INDEX *x3_indexes) {
		self.__get_dir_entry = clib.get_dir_entry
		self.__get_dir_entry.argtypes = [POINTER(X3_DIRECTORY),POINTER(X3_DIRECTORY_INDEX)]
		self.__get_dir_entry.restype = c_void_p
		# uint32_t camf_find_sec_by_str(uint8_t* buffer, long int buffer_size, char* srch_str, CAMF_SEC* sec_ptr);
		self.__camf_find_tag = clib.camf_find_sec_by_str
		self.__camf_find_tag.argtypes = [POINTER(c_uint8),c_uint64,POINTER(c_uint8),POINTER(CAMF_SEC)]
		self.__camf_find_tag.restype = POINTER(CAMF_SEC)
		#void camf_cmbm_mat_cpy(CAMF_SEC* sec_hdr, uint8_t* buffer, uint32_t buffer_size);
		self.__camf_cmbm_mat_cpy = clib.camf_cmbm_mat_cpy
		self.__camf_cmbm_mat_cpy.argtypes = [POINTER(CAMF_SEC),POINTER(c_uint8),c_uint32]
		self.__camf_cmbm_mat_cpy.restype = c_void_p
		# int extract_x3_camf_buf(uint8_t* raw_file, uint64_t file_size, X3_DIRECTORY*, X3_CAMF_DATA*);
		self.__extract_x3_camf_buf = clib.extract_x3_camf_buf
		self.__extract_x3_camf_buf.argtypes = [POINTER(c_uint8),c_uint64,POINTER(X3_DIRECTORY),POINTER(X3_CAMF_DATA)]
		self.__extract_x3_camf_buf.restype = c_int

	# #########################################################################
	# Reads the directory of an X3F held in file_buffer (uint8 numpy array of
	# the whole file). Returns (buffer, pointer, directory, directory_index).
	# The C code checks every section against the buffer size, so a truncated
	# or corrupt file raises ValueError here instead of being read past its end.
	# #########################################################################
	def __read_directory(self,file_buffer):
		buf = np.ascontiguousarray(file_buffer, dtype=np.uint8).reshape(-1)	# no copy for a uint8 array or view
		buf_ptr = buf.ctypes.data_as(POINTER(c_uint8))
		directory = X3_DIRECTORY()
		directory_index = X3_DIRECTORY_INDEX()
		if self.__extract_x3_dictionary_buf(buf_ptr,buf.nbytes,byref(directory)) != 0:
			raise ValueError("Not a readable X3F: its directory or a section does not fit the %d byte buffer (truncated or corrupt)" % buf.nbytes)
		self.__get_dir_entry(byref(directory),byref(directory_index))
		return buf,buf_ptr,directory,directory_index

	# #########################################################################
	# This Function takes a Directory and Returns the Index Locations.
	# This is helpful because we need a few locations, and the code to find
	# them otherwise is ugly
	# #########################################################################
	def __get_dir_entry_table(self,directory_ptr):
		table = X3_DIRECTORY_INDEX()
		self.__get_dir_entry(directory_ptr,byref(table))

		return table

	# #########################################################################
	# Search for a Section by an ID string
	# #########################################################################
	def __camf_find_sec_by_str(self,camf_buf,camf_buf_size,id_str):
		#print("__camf_find_sec_by_str %d\n\n\n"%(camf_buf_size))

		camf_sec 	= CAMF_SEC()

		#Setup the String
		c_safe_str  = id_str + "\0"
		array_str	= np.frombuffer(c_safe_str.encode('utf-8'),dtype=np.uint8)
		c_type_str  = array_str.ctypes.data_as(POINTER(c_uint8))

		#On a miss the C code sets sec_size to 0xFFFFFFFF and both pointers to NULL
		self.__camf_find_tag(camf_buf,camf_buf_size,c_type_str,byref(camf_sec))

		return camf_sec

	# #########################################################################
	# get us the Format Type in a easy to use way
	# #########################################################################
	def __get_format_type(self,camf_sec):
		fmt_type	= None
		size 		= 0
		data_hdr 	= ctypes.cast(camf_sec.camf_data_hdr,POINTER(CAMF_DATA_HDR)).contents
		data_type 	= data_hdr.cmbm_hdr.format.num
		#print("DATA TYPE: %d"%(data_type))
		#print("")
		if(data_type  == 0): # Signed   16 bit Int [0]
			fmt_type = np.int16
			size     = 2
		if(data_type  == 1): # Signed   32 bit Int [1]
			fmt_type = np.int32
			size     = 4
		if(data_type  == 2): # Signed   32 bit Int [2]
			fmt_type = np.int32
			size     = 4
		if(data_type  == 3): # 32 bit Float [3]
			fmt_type = np.float32
			size     = 4
		if(data_type  == 4): 
			pass
		if(data_type  == 5): #  8 bit byte [5]
			fmt_type = np.uint8
			size     = 1
		if(data_type  == 6): # Unsigned 16 bit int [6]
			fmt_type = np.uint16
			size     = 2

		if fmt_type is None:
			raise ValueError("CAMF matrix data type %d is not supported" % data_type)

		return fmt_type,size

	# #########################################################################
	# get us the matrix we want to use
	# #########################################################################
	def __get_numpy_matrix(self,camf_sec):
		#Get the Matrix Info

		
		data_hdr = ctypes.cast(camf_sec.camf_data_hdr,POINTER(CAMF_DATA_HDR)).contents
		matrix_hdr	= data_hdr.cmbm_hdr

		#We need to figure out:
		#1) The Data Type
		fmt_type,fmt_size 	= self.__get_format_type(camf_sec)
		#2) The Dimensions
		num_dims 	= matrix_hdr.num_dim.num
		if not 0 < num_dims <= len(matrix_hdr.dims):
			raise ValueError("CAMF matrix has %d dimensions, expected 1 to %d" % (num_dims, len(matrix_hdr.dims)))

		mat_shape = [matrix_hdr.dims[i].dim_size.num for i in range(num_dims)]
		matrix = np.zeros(tuple(mat_shape), dtype=fmt_type)

		size = matrix.size * fmt_size
		
		return matrix,size


	# #########################################################################
	# This Function is given a pointer to decoded CAMF data, and an ID to
	# search for. It then returns a NUMPY array of that matrix
	# #########################################################################
	def get_camf_matrix(self,camf_data,id_str):
		#Step 1: Find the String
		#set our data fields
		camf_buf_ptr			= camf_data.ctypes.data_as(POINTER(c_uint8))
		camf_buf_size			= camf_data.size

		#camf_sec 	= CAMF_SEC()
		
		#The CAM sec has the data we care about
		camf_sec = self.__camf_find_sec_by_str(camf_buf_ptr,camf_buf_size,id_str)
		#The C search leaves sec_size at -1 (0xFFFFFFFF) when it reaches the end without a match.
		#In that case camf_sec points at the LAST record, so copying from it would return garbage.
		if camf_sec.sec_size.num == 0xFFFFFFFF:
			return None
		#Only CMbM records hold a matrix: reading a CMbT (text) or CMbP (property list) as one gives garbage
		tag = bytes(camf_sec.camf_hdr.contents.camf_tag.array)
		if tag != b"CMbM":
			raise ValueError("CAMF record %r is a %s record, not a matrix (CMbM)" % (id_str, tag.decode("ascii", "replace")))

		#Step 2: Get the Matrix Info
		matrix,matrix_size = self.__get_numpy_matrix(camf_sec)
		#Now copy into the NUMPY array
		matrix_data_ptr = matrix.ctypes.data_as(POINTER(c_uint8))
		self.__camf_cmbm_mat_cpy(camf_sec,matrix_data_ptr,matrix_size)

		return matrix

	# #########################################################################
	# Decode only the CAMF metadata of an X3F buffer (no image data, ~5 ms).
	# file_buffer: uint8 numpy array of the whole X3F (a read-only view into an
	# X3I frame works too). Returns the decoded CAMF as a uint8 numpy array.
	# #########################################################################
	def extract_camf_data(self,file_buffer):
		file_buffer,file_buf_ptr,directory,directory_index = self.__read_directory(file_buffer)
		if directory_index.x3_camf_index == 0xFF:
			raise ValueError("No CAMF section in this file")
		camf_dict 		= directory.entries[directory_index.x3_camf_index].header.x3_camf.x3_camf_v5
		layer_camf		= np.zeros(camf_dict.size, dtype=np.uint8)
		camf_data 		= X3_CAMF_DATA()
		camf_data.data_size = camf_dict.size
		camf_data.data 	= layer_camf.ctypes.data_as(POINTER(c_uint8))
		if self.__extract_x3_camf_buf(file_buf_ptr,file_buffer.nbytes,byref(directory),byref(camf_data)) != 0:
			raise ValueError("CAMF decode failed: the CAMF section is truncated or corrupt")
		return layer_camf

	# #########################################################################
	# This function takes a file buffer and returns the 4 parts you need for
	# a raw image. The three layers (Unmodified) and the Metadata (Unmodified)
	# Other provided tools in this python toolkit can then preform the needed
	# Metadata extraction or Raw file corrections. Or this can be done by the
	# User in their own python implemntation.
	# #########################################################################
	# threads: 2 (default) for viewing one image; 1 for batch work, running one image per CPU
	# in parallel (ctypes releases the GIL during the call, so Python threads work for that).
	# #########################################################################
	def extract_raw_data(self,file_buffer,threads=2):
		return self.__extract(self.__extract_x3_raw_buf_mt,file_buffer,threads)

	# #########################################################################
	# The same as extract_raw_data (identical output), as fast as possible: the
	# layers and CAMF are cut into pieces decoded on up to `threads` threads.
	# Best at the number of physical cores (SMT threads don't help, and 32 on a
	# 16 core CPU is slower than 16), so the default is the logical CPU count
	# capped at FAST_DEFAULT_THREADS.
	# #########################################################################
	def extract_raw_data_fast(self,file_buffer,threads=None):
		if threads is None:
			threads = min(os.cpu_count() or 4, FAST_DEFAULT_THREADS)
		return self.__extract(self.__extract_x3_raw_buf_split,file_buffer,threads)

	def __extract(self,decode,file_buffer,threads):
		#Read the directory and find the RAW and CAMF entries (get_dir_entry in C returns their indexes)
		file_buffer,file_buf_ptr,directory,directory_index = self.__read_directory(file_buffer)
		#get_dir_entry sets an index to 0xFF (X3_DIR_INDEX_NONE) when the section is missing
		if directory_index.x3_imag_index == 0xFF or directory_index.x3_camf_index == 0xFF:
			raise ValueError("No supported Quattro RAW (data_fmt 37/39) or CAMF section in this file")
		#Now that we have those locations we can get our sections
		#THe Raw Data
		raw_entry 	= directory.entries[directory_index.x3_imag_index].header
		img_dict 	= raw_entry.x3_imagQ

		#The Camf Data
		camf_entry = directory.entries[directory_index.x3_camf_index].header
		camf_dict	= camf_entry.x3_camf.x3_camf_v5

		#We "Malloc" Our data that we are going to need
		layer_red 	= np.zeros((img_dict.bottom_dim[1],img_dict.bottom_dim[0]), dtype=np.uint16)
		layer_green = np.zeros((img_dict.middle_dim[1],img_dict.middle_dim[0]), dtype=np.uint16)
		layer_blue 	= np.zeros((img_dict.top_dim[1],img_dict.top_dim[0]), dtype=np.uint16)
		layer_camf	= np.zeros(camf_dict.size, dtype=np.uint8)

		raw_data 					= X3_RAW_DATA()
		camf_data 					= X3_CAMF_DATA()

		raw_data.layers[0].dim[0] 	= img_dict.bottom_dim[0]
		raw_data.layers[0].dim[1] 	= img_dict.bottom_dim[1]

		raw_data.layers[1].dim[0] 	= img_dict.middle_dim[0]
		raw_data.layers[1].dim[1] 	= img_dict.middle_dim[1]

		raw_data.layers[2].dim[0] 	= img_dict.top_dim[0]
		raw_data.layers[2].dim[1] 	= img_dict.top_dim[1]

		raw_data.layers[0].data 	= layer_red.ctypes.data_as(POINTER(c_uint8))
		raw_data.layers[1].data 	= layer_green.ctypes.data_as(POINTER(c_uint8))
		raw_data.layers[2].data 	= layer_blue.ctypes.data_as(POINTER(c_uint8))

		camf_data.data_size 		= camf_dict.size
		camf_data.data 				= layer_camf.ctypes.data_as(POINTER(c_uint8))
		

		status = decode(file_buf_ptr,file_buffer.nbytes,byref(directory),byref(raw_data),byref(camf_data),int(threads))
		if status != 0:
			raise ValueError("libx3fsak could not decode this file: it is truncated or corrupt (status %d)" % status)

		return layer_red,layer_green,layer_blue,layer_camf
