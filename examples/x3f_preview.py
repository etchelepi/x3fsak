#! /usr/bin/python3

# #########################################################################
# Quick preview of a Quattro X3F using x3fsak (raw layers + CAMF). Needs OpenCV (opencv-python).
#
#   python x3f_preview.py -f test.X3F            # show in a window (any key closes)
#   python x3f_preview.py -f test.X3F -s out.png # also save the preview
#   python x3f_preview.py -f test.X3F -s out.png --no-show
#
# This is a rough preview, not a correct conversion: no linearisation,
# flat-field, focus-pixel or defect correction yet.
# #########################################################################
import sys,os
import numpy as np
import cv2
import x3fsak
import argparse

init_x3i = x3fsak.ImgSet()

# #########################################################################
# Some Defintions
# #########################################################################
#Adobe to xyz matrix
ccm_argb_xyz = np.array([	[0.5767309,  0.1855540,  0.1881852],
                            [0.2973769,  0.6273491,  0.0752741],
                            [0.0270343,  0.0706872,  0.9911085]])

#Prophoto to xyz matrix
ccm_prophoto_xyz = np.array([	[0.7976749,  0.1351917,  0.0313534],
                                [0.2880402,  0.7118741,  0.0000857],
                                [0.0000000,  0.0000000,  0.8252100]])


#srgb to xyz Matrix
ccm_srgb_xyz = np.array([	[0.4124564, 0.3575761, 0.1804375],
                            [0.2126729, 0.7151522, 0.0721750],
                            [0.0193339, 0.1191920, 0.9503041]])
#xyz to srgb matrix
ccm_xyz_srgb = np.array([	[3.2406,  -1.5372, -0.49864],
                            [-0.9689,  1.8758,  0.0415],
                            [ 0.0557, -0.2040,  1.0507]])

# #########################################################################
# Some Defintions
# #########################################################################
def gen_sRGB_gamma_lut():
    lut      = np.arange(256,dtype="uint8")
    for x in range (0,255): #Over the range of values that are valid inputs
        V = x/255 #calculate our linear position

        if(V < 0.0031308):
            Vx = int(V * 12.92) * 255
        else:
            Vx = ((1.055 * (V**(1/2.4))) - 0.055) * 255

        lut[x] = int(Vx)
    return lut

# #########################################################################
# This is a basic gamma lut
# #########################################################################

def make_lut(gamma):
    lut = np.arange(65536)
    for x in range(0,16384):
        lut[x] = int ( 255.0 * ((x/16384.0)**(1/gamma)))
    for x in range (16384,65536):
        lut[x] = 255
    return lut
# #########################################################################
# This is a simple attempt at a sRGB gamma curve
# #########################################################################
def make_srgb_lut(bitdepth):
    #I am going to make it always a 16 bit lut
    srgb_lut = np.arange(65536)
    max_value = int(2**bitdepth)
    gamma_cutoff = int((2**bitdepth)* 0.04045)
    #The Linear gamma
    for x in range(0,gamma_cutoff):
        srgb_lut[x] = int ( 255.0 * ((x/gamma_cutoff)))
    #The non linear gamma
    for x in range(gamma_cutoff,max_value):
        srgb_lut[x] = int ( 255.0 * ((x/max_value)**(1/2.4)))
    #Over exposed
    for x in range (max_value,65536):
        srgb_lut[x] = 255
    return srgb_lut
# #########################################################################
# 3x1 to 3x3 idenity matrix
# #########################################################################
def matrix_3_1_expand(input_matrix):
    matrix = np.array([[0.0,0.0,0.0],[0.0,0.0,0.0],[0.0,0.0,0.0]])
    for x in range(0,3):
        matrix[x,x] = input_matrix[x]
    return matrix
# #########################################################################
# Function to caculate an average black level
# #########################################################################
def get_black_level (image_layer,active_h,active_w,full_h,full_w):
    BO = 15 #Border offset
    height_size = int((full_h-active_h)/2)
    width_size 	= int((full_w-active_w)/2)
    top 		= np.average(image_layer[BO:height_size-BO,BO:(full_w-BO)])
    bottom		= np.average(image_layer[(active_h+height_size+BO):(full_h-BO),BO:(full_w-BO)])
    left 		= np.average(image_layer[BO:(full_h-BO),BO:(width_size-BO)])
    right		= np.average(image_layer[BO:(full_h-BO),(active_w+width_size+BO):(full_w-BO)])

    top_std 		= np.std(image_layer[BO:height_size-BO,BO:(full_w-BO)])
    bottom_std		= np.std(image_layer[(active_h+height_size+BO):(full_h-BO),BO:(full_w-BO)])
    left_std 		= np.std(image_layer[BO:(full_h-BO),BO:(width_size-BO)])
    right_std		= np.std(image_layer[BO:(full_h-BO),(active_w+width_size+BO):(full_w-BO)])
    #print("TOP: ",top,top_std)
    #print("BTM: ",bottom,bottom_std)
    #print("LFT: ",left,left_std)
    #print("RGT: ",right,right_std)
    return int((top+bottom+left+right)/4)

# #########################################################################
# Look up a CAMF matrix, with a default if this camera does not have it
# (e.g. DigitalISOGain only exists on the sd Quattro H)
# #########################################################################
def get_camf(camf_data, name, default=None):
    value = init_x3i.get_camf_matrix(camf_data, name)
    if value is None:
        if default is None:
            raise KeyError("CAMF record not found: %s" % name)
        print("CAMF record %s not in this file, using %s" % (name, default))
        return np.array(default)
    return value

# #########################################################################
# We generate the Correction Matrix from the CAMF data and return it.
# #########################################################################
def get_correction_matrix(camf_data):
    TempGainFact		= get_camf(camf_data,"TempGainFact")
    digital_iso 		= get_camf(camf_data,"DigitalISOGain",[1.0,1.0,1.0])
    SunlightWBGain 		= get_camf(camf_data,"SunlightWBGain")
    SunlightCCMatrix	= get_camf(camf_data,"SunlightCCMatrix")

    #Step 1: Caculate our GAIN correction
    gain = digital_iso * TempGainFact * SunlightWBGain

    idenity_gain = matrix_3_1_expand(gain)

    sunlight_fix = np.matmul(idenity_gain,np.flipud(np.fliplr(SunlightCCMatrix.T)))

    return sunlight_fix
# #########################################################################
# We generate the Correction Matrix from the CAMF data and return it.
# #########################################################################
def get_raw_offset(camf_data):
    return get_camf(camf_data,"RawOffset")
# #########################################################################
# We generate the Correction Matrix from the CAMF data and return it.
# #########################################################################
def get_bitdepth(camf_data):
    return get_camf(camf_data,"ImageDepth")

# #########################################################################
#
# #########################################################################
def get_raw_data(filename):
    #Save the file to a buffer
    data_buf = np.fromfile(filename,dtype='uint8')

    bottom_layer,middle_layer,top_layer,camf_layer = init_x3i.extract_raw_data(data_buf)

    return bottom_layer,middle_layer,top_layer,camf_layer

# #########################################################################
# Build an 8 bit BGR preview from the raw layers and the CAMF data.
# The image areas come from CAMF in top-layer pixels; the bottom and middle
# layers are half resolution, so their coordinates are halved.
# #########################################################################
def get_img_from_raw(bottom_layer,middle_layer,top_layer,camf_layer,width=900):
    x0,y0,x1,y1	= [int(v) for v in get_camf(camf_layer,"ActiveImageArea")]
    active_w	= x1 - x0 + 1
    active_h	= y1 - y0 + 1
    height		= int(round(width * active_h / active_w))

    #Caculate the Black level offsets from the masked border around the active area
    top_bl 		= get_black_level(top_layer,active_h,active_w,*top_layer.shape)
    middle_bl 	= get_black_level(middle_layer,active_h//2,active_w//2,*middle_layer.shape)
    bottom_bl 	= get_black_level(bottom_layer,active_h//2,active_w//2,*bottom_layer.shape)
    print("Black levels top %d middle %d bottom %d (CAMF RawOffset %s)"%(top_bl,middle_bl,bottom_bl,get_raw_offset(camf_layer)))

    #Crop to the active area
    top_layer	 = top_layer[y0:y1+1, x0:x1+1]
    middle_layer = middle_layer[y0//2:(y1+1)//2, x0//2:(x1+1)//2]
    bottom_layer = bottom_layer[y0//2:(y1+1)//2, x0//2:(x1+1)//2]

    #Subtract the Black offset
    top_layer		= np.maximum(top_layer, top_bl)
    middle_layer	= np.maximum(middle_layer, middle_bl)
    bottom_layer	= np.maximum(bottom_layer, bottom_bl)
    #Scale The Layers and subtract the black offset
    r = cv2.resize((bottom_layer-bottom_bl),(width,height), interpolation = cv2.INTER_AREA)
    g = cv2.resize((middle_layer-middle_bl),(width,height), interpolation = cv2.INTER_AREA)
    b = cv2.resize((top_layer-top_bl),(width,height), interpolation = cv2.INTER_AREA)

    #Start Process
    ccm = get_correction_matrix(camf_layer)
    bgr16 = np.dstack((r,g,b))
    scaled_bgr16 = bgr16/(2.0**int(get_bitdepth(camf_layer)[0]))

    sRGB_image = np.matmul(scaled_bgr16,ccm)

    sRGB_image = sRGB_image + abs(np.min(sRGB_image))
    sRGB_image = sRGB_image/(np.max(sRGB_image))

    srgb8 = sRGB_image * 255
    bgr8 = cv2.cvtColor(srgb8.astype('uint8'), cv2.COLOR_RGB2BGR)

    lut = gen_sRGB_gamma_lut()
    return lut[bgr8]


###############################################################################
# THE PROGRAM BEGINS
# This is a simple test of the Python Editing Process. The Goal is to display
# A given image using only the LIB and the provided RAW file to make all the
# Correct Adjustments
###############################################################################
################################################################################
# Main allows a user to set a command
################################################################################
def main():
    """ MAIN
    """

    #Get our arguments
    parser = argparse.ArgumentParser()
    parser.add_argument('--file','-f',type=str,default="test.X3F", help='The File to Open')
    parser.add_argument('--save','-s',type=str,default=None, help='Save the preview to this image file')
    parser.add_argument('--width','-w',type=int,default=900, help='Preview width in pixels')
    parser.add_argument('--no-show',action='store_true', help='Do not open a window')
    args = parser.parse_args()

    file_name = args.file

    if not os.path.isfile(file_name):
        print("File not found: %s"%(file_name))
        return 1

    #Open the file from the buffer
    bottom_layer,middle_layer,top_layer,camf_layer = get_raw_data(file_name)
    print(top_layer.shape)
    print(middle_layer.shape)
    print(bottom_layer.shape)
    print(len(camf_layer))

    preview = get_img_from_raw(bottom_layer,middle_layer,top_layer,camf_layer,args.width)

    if args.save:
        cv2.imwrite(args.save,preview)
        print("Saved %s"%(args.save))
    if not args.no_show:
        cv2.imshow(os.path.basename(file_name),preview)
        cv2.waitKey(0)
        cv2.destroyAllWindows()
    return 0



if __name__ == '__main__':
    sys.exit(main())
