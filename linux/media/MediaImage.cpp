//
// MediaImage.cpp (Linux engine host): image decoding and encoding through
// libjpeg(-turbo), libpng, giflib, libwebp and libtiff, plus BMP by hand.
// Stands in for the ImageServices and GFLImageServices plugins.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "Media.h"

#include <algorithm>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include <jpeglib.h>
#include <jerror.h>
#include <png.h>
#include <gif_lib.h>
#include <webp/decode.h>
#include <tiffio.h>

namespace media {

bool GrabPicture(const std::string& path, bool scanOnly, Image& image);	// MediaAV.cpp

namespace {

bool TooLarge(uint64_t width, uint64_t height)
{
	return width == 0 || height == 0 || width > 65535 || height > 65535 || width * height > MaxPixels;
}

// Allocate the pixels, filled with grey (what a truncated image shows).
void Allocate(Image& image, int width, int height, int components)
{
	image.width = width;
	image.height = height;
	image.components = components;
	image.pixels.assign( Image::Pitch( width, components ) * height, 0x80 );
}

uint32_t Get16(const uint8_t* p) { return p[0] | ( p[1] << 8 ); }
uint32_t Get32(const uint8_t* p) { return p[0] | ( p[1] << 8 ) | ( p[2] << 16 ) | ( (uint32_t)p[3] << 24 ); }

// --- JPEG ---------------------------------------------------------------

struct JpegError
{
	jpeg_error_mgr mgr;
	jmp_buf jump;
	bool truncated;
};

void JpegErrorExit(j_common_ptr cinfo)
{
	longjmp( reinterpret_cast< JpegError* >( cinfo->err )->jump, 1 );
}

void JpegEmit(j_common_ptr cinfo, int level)
{
	JpegError* err = reinterpret_cast< JpegError* >( cinfo->err );
	if ( level < 0 )
	{
		if ( err->mgr.msg_code == JWRN_JPEG_EOF )
			err->truncated = true;
		err->mgr.num_warnings++;
	}
}

void JpegQuiet(j_common_ptr) {}

bool DecodeJPEG(const uint8_t* data, size_t length, bool scanOnly, bool partialOk, Image& image)
{
	jpeg_decompress_struct cinfo;
	JpegError err;
	std::vector< uint8_t > row;			// before setjmp: nothing to unwind
	cinfo.err = jpeg_std_error( &err.mgr );
	err.mgr.error_exit = JpegErrorExit;
	err.mgr.emit_message = JpegEmit;
	err.mgr.output_message = JpegQuiet;
	err.truncated = false;

	if ( setjmp( err.jump ) )
	{
		jpeg_destroy_decompress( &cinfo );
		return false;
	}

	jpeg_create_decompress( &cinfo );
	jpeg_mem_src( &cinfo, data, (unsigned long)length );
	jpeg_read_header( &cinfo, TRUE );

	const bool cmyk = cinfo.jpeg_color_space == JCS_CMYK || cinfo.jpeg_color_space == JCS_YCCK;
	const bool grey = cinfo.jpeg_color_space == JCS_GRAYSCALE;
	image.width = (int)cinfo.image_width;
	image.height = (int)cinfo.image_height;
	image.components = grey ? 1 : 3;
	image.bitsPerPixel = cinfo.num_components * 8;
	image.greyscale = grey;
	if ( scanOnly || TooLarge( image.width, image.height ) )
	{
		jpeg_destroy_decompress( &cinfo );
		return scanOnly && image.width > 0 && image.height > 0;
	}

	cinfo.out_color_space = cmyk ? JCS_CMYK : grey ? JCS_GRAYSCALE : JCS_RGB;
	jpeg_start_decompress( &cinfo );
	Allocate( image, (int)cinfo.output_width, (int)cinfo.output_height, grey ? 1 : 3 );
	if ( cmyk )
		row.resize( (size_t)cinfo.output_width * 4 );

	const size_t pitch = image.Pitch();
	while ( cinfo.output_scanline < cinfo.output_height )
	{
		uint8_t* out = image.pixels.data() + pitch * cinfo.output_scanline;
		JSAMPROW rows[ 1 ] = { cmyk ? row.data() : out };
		if ( jpeg_read_scanlines( &cinfo, rows, 1 ) != 1 )
			break;
		if ( cmyk )
		{
			// Adobe writes CMYK inverted, as nearly every CMYK JPEG is.
			const bool inverted = cinfo.saw_Adobe_marker;
			for ( unsigned x = 0; x < cinfo.output_width; ++x )
			{
				unsigned c = row[ x * 4 ], m = row[ x * 4 + 1 ], y = row[ x * 4 + 2 ], k = row[ x * 4 + 3 ];
				if ( ! inverted )
				{
					c = 255 - c; m = 255 - m; y = 255 - y; k = 255 - k;
				}
				out[ x * 3 ]     = (uint8_t)( c * k / 255 );
				out[ x * 3 + 1 ] = (uint8_t)( m * k / 255 );
				out[ x * 3 + 2 ] = (uint8_t)( y * k / 255 );
			}
		}
	}
	jpeg_finish_decompress( &cinfo );
	jpeg_destroy_decompress( &cinfo );

	if ( err.truncated && ! partialOk )
	{
		image.pixels.clear();
		return false;
	}
	return true;
}

bool EncodeJPEG(const Image& image, int quality, std::vector< uint8_t >& out)
{
	jpeg_compress_struct cinfo;
	JpegError err;
	unsigned char* buffer = NULL;
	unsigned long size = 0;
	cinfo.err = jpeg_std_error( &err.mgr );
	err.mgr.error_exit = JpegErrorExit;
	err.mgr.output_message = JpegQuiet;

	if ( setjmp( err.jump ) )
	{
		jpeg_destroy_compress( &cinfo );
		free( buffer );
		return false;
	}

	jpeg_create_compress( &cinfo );
	jpeg_mem_dest( &cinfo, &buffer, &size );
	cinfo.image_width = image.width;
	cinfo.image_height = image.height;
	cinfo.input_components = image.components;
	cinfo.in_color_space = image.components == 1 ? JCS_GRAYSCALE : JCS_RGB;
	jpeg_set_defaults( &cinfo );
	jpeg_set_quality( &cinfo, std::max( 1, std::min( 100, quality ) ), TRUE );
	jpeg_start_compress( &cinfo, TRUE );
	const size_t pitch = image.Pitch();
	while ( cinfo.next_scanline < cinfo.image_height )
	{
		JSAMPROW rows[ 1 ] = { const_cast< uint8_t* >( image.pixels.data() + pitch * cinfo.next_scanline ) };
		jpeg_write_scanlines( &cinfo, rows, 1 );
	}
	jpeg_finish_compress( &cinfo );
	jpeg_destroy_compress( &cinfo );

	out.assign( buffer, buffer + size );
	free( buffer );
	return true;
}

// --- PNG (libpng's simplified API) ----------------------------------------

// Copy tightly packed rows into padded ones, or back.
void Pad(const uint8_t* in, Image& image)
{
	const size_t tight = (size_t)image.width * image.components;
	for ( int y = 0; y < image.height; ++y )
		memcpy( image.pixels.data() + image.Pitch() * y, in + tight * y, tight );
}

bool DecodePNG(const uint8_t* data, size_t length, bool scanOnly, Image& image)
{
	png_image png;
	memset( &png, 0, sizeof( png ) );
	png.version = PNG_IMAGE_VERSION;
	if ( ! png_image_begin_read_from_memory( &png, data, length ) )
		return false;

	const bool alpha = ( png.format & PNG_FORMAT_FLAG_ALPHA ) != 0;
	const bool colour = ( png.format & PNG_FORMAT_FLAG_COLOR ) != 0;
	image.width = (int)png.width;
	image.height = (int)png.height;
	image.components = alpha ? 4 : colour ? 3 : 1;
	image.greyscale = ! colour;
	image.bitsPerPixel = ( png.format & PNG_FORMAT_FLAG_COLORMAP ) ? 8 : colour ? ( alpha ? 32 : 24 ) : 8;
	if ( scanOnly || TooLarge( png.width, png.height ) )
	{
		png_image_free( &png );
		return scanOnly;
	}

	png.format = alpha ? PNG_FORMAT_RGBA : colour ? PNG_FORMAT_RGB : PNG_FORMAT_GRAY;
	std::vector< uint8_t > tight( PNG_IMAGE_SIZE( png ) );
	if ( ! png_image_finish_read( &png, NULL, tight.data(), 0, NULL ) )
	{
		png_image_free( &png );
		return false;
	}
	Allocate( image, image.width, image.height, image.components );
	Pad( tight.data(), image );
	return true;
}

bool EncodePNG(const Image& image, std::vector< uint8_t >& out)
{
	png_image png;
	memset( &png, 0, sizeof( png ) );
	png.version = PNG_IMAGE_VERSION;
	png.width = image.width;
	png.height = image.height;
	png.format = image.components == 4 ? PNG_FORMAT_RGBA : image.components == 3 ? PNG_FORMAT_RGB : PNG_FORMAT_GRAY;

	std::vector< uint8_t > tight( (size_t)image.width * image.components * image.height );
	const size_t row = (size_t)image.width * image.components;
	for ( int y = 0; y < image.height; ++y )
		memcpy( tight.data() + row * y, image.pixels.data() + image.Pitch() * y, row );

	png_alloc_size_t size = 0;
	if ( ! png_image_write_to_memory( &png, NULL, &size, 0, tight.data(), 0, NULL ) )
		return false;
	out.resize( size );
	if ( ! png_image_write_to_memory( &png, out.data(), &size, 0, tight.data(), 0, NULL ) )
		return false;
	out.resize( size );
	return true;
}

// --- GIF (the first frame) ----------------------------------------------

struct GifSource
{
	const uint8_t* data;
	size_t length;
	size_t offset;
};

int GifRead(GifFileType* gif, GifByteType* buffer, int count)
{
	GifSource* src = static_cast< GifSource* >( gif->UserData );
	const size_t n = std::min( (size_t)count, src->length - src->offset );
	memcpy( buffer, src->data + src->offset, n );
	src->offset += n;
	return (int)n;
}

bool DecodeGIF(const uint8_t* data, size_t length, bool scanOnly, Image& image)
{
	GifSource src = { data, length, 0 };
	int error = 0;
	GifFileType* gif = DGifOpen( &src, GifRead, &error );
	if ( ! gif )
		return false;
	struct Closer { GifFileType* gif; ~Closer() { int e; DGifCloseFile( gif, &e ); } } closer = { gif };

	image.width = gif->SWidth;
	image.height = gif->SHeight;
	image.bitsPerPixel = gif->SColorMap ? gif->SColorMap->BitsPerPixel : 8;
	image.components = 3;
	if ( scanOnly )
		return image.width > 0 && image.height > 0;
	if ( TooLarge( gif->SWidth, gif->SHeight ) )
		return false;

	if ( DGifSlurp( gif ) != GIF_OK || gif->ImageCount < 1 )
		return false;
	const SavedImage& frame = gif->SavedImages[ 0 ];
	const ColorMapObject* map = frame.ImageDesc.ColorMap ? frame.ImageDesc.ColorMap : gif->SColorMap;
	if ( ! map || ! frame.RasterBits )
		return false;
	image.bitsPerPixel = map->BitsPerPixel;

	GraphicsControlBlock gcb;
	int transparent = NO_TRANSPARENT_COLOR;
	if ( DGifSavedExtensionToGCB( gif, 0, &gcb ) == GIF_OK )
		transparent = gcb.TransparentColor;

	// The frame on the logical screen; uncovered and transparent pixels
	// are transparent (RGBA) or, with no transparency, the background.
	const int components = transparent != NO_TRANSPARENT_COLOR ? 4 : 3;
	Allocate( image, gif->SWidth, gif->SHeight, components );
	GifColorType background = { 255, 255, 255 };
	if ( gif->SColorMap && gif->SBackGroundColor < gif->SColorMap->ColorCount )
		background = gif->SColorMap->Colors[ gif->SBackGroundColor ];
	for ( int y = 0; y < image.height; ++y )
	{
		uint8_t* out = image.pixels.data() + image.Pitch() * y;
		for ( int x = 0; x < image.width; ++x, out += components )
		{
			out[ 0 ] = background.Red; out[ 1 ] = background.Green; out[ 2 ] = background.Blue;
			if ( components == 4 ) out[ 3 ] = 0;
		}
	}

	const GifImageDesc& desc = frame.ImageDesc;
	for ( int y = 0; y < desc.Height; ++y )
	{
		const int ty = desc.Top + y;
		if ( ty < 0 || ty >= image.height )
			continue;
		const GifByteType* in = frame.RasterBits + (size_t)desc.Width * y;
		uint8_t* out = image.pixels.data() + image.Pitch() * ty;
		for ( int x = 0; x < desc.Width; ++x )
		{
			const int tx = desc.Left + x;
			if ( tx < 0 || tx >= image.width )
				continue;
			const int index = in[ x ];
			if ( index == transparent || index >= map->ColorCount )
				continue;
			uint8_t* p = out + tx * components;
			p[ 0 ] = map->Colors[ index ].Red;
			p[ 1 ] = map->Colors[ index ].Green;
			p[ 2 ] = map->Colors[ index ].Blue;
			if ( components == 4 ) p[ 3 ] = 255;
		}
	}
	return true;
}

// --- BMP (uncompressed and bit fields; no RLE) ----------------------------

int MaskShift(uint32_t mask) { int n = 0; while ( mask && ! ( mask & 1 ) ) { mask >>= 1; ++n; } return n; }
int MaskBits(uint32_t mask) { int n = 0; mask >>= MaskShift( mask ); while ( mask & 1 ) { mask >>= 1; ++n; } return n; }
uint8_t Scale(uint32_t value, uint32_t mask)
{
	if ( ! mask ) return 0;
	const int bits = MaskBits( mask );
	value = ( value & mask ) >> MaskShift( mask );
	return bits >= 8 ? (uint8_t)( value >> ( bits - 8 ) ) : (uint8_t)( value * 255 / ( ( 1u << bits ) - 1 ) );
}

bool DecodeBMP(const uint8_t* data, size_t length, bool scanOnly, Image& image)
{
	if ( length < 26 || data[ 0 ] != 'B' || data[ 1 ] != 'M' )
		return false;
	const uint32_t offBits = Get32( data + 10 );
	const uint32_t headerSize = Get32( data + 14 );
	if ( headerSize < 12 || 14 + (uint64_t)headerSize > length )
		return false;

	int64_t width, height;
	unsigned bpp, compression = 0, colours = 0;
	const uint8_t* h = data + 14;
	if ( headerSize == 12 )		// OS/2 BITMAPCOREHEADER
	{
		width = Get16( h + 4 );
		height = (int16_t)Get16( h + 6 );
		bpp = Get16( h + 10 );
	}
	else
	{
		if ( headerSize < 40 )
			return false;
		width = (int32_t)Get32( h + 4 );
		height = (int32_t)Get32( h + 8 );
		bpp = Get16( h + 14 );
		compression = Get32( h + 16 );
		colours = Get32( h + 32 );
	}
	const bool topDown = height < 0;
	if ( topDown ) height = -height;
	if ( width <= 0 || height <= 0 )
		return false;

	uint32_t masks[ 4 ] = {};
	if ( compression == 3 || compression == 6 )		// BI_BITFIELDS, BI_ALPHABITFIELDS
	{
		// After a 40-byte header, or inside a V2 to V5 one.
		const uint8_t* m = h + 40;
		const bool alpha = headerSize >= 56 || compression == 6;
		if ( 14 + 40 + ( alpha ? 16u : 12u ) > length )
			return false;
		masks[ 0 ] = Get32( m ); masks[ 1 ] = Get32( m + 4 ); masks[ 2 ] = Get32( m + 8 );
		if ( alpha ) masks[ 3 ] = Get32( m + 12 );
	}
	else if ( compression != 0 )
		return false;		// RLE, JPEG or PNG inside a BMP
	else if ( bpp == 16 )
	{
		masks[ 0 ] = 0x7C00; masks[ 1 ] = 0x03E0; masks[ 2 ] = 0x001F;
	}
	else if ( bpp == 32 )
	{
		masks[ 0 ] = 0xFF0000; masks[ 1 ] = 0xFF00; masks[ 2 ] = 0xFF;
	}
	if ( bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32 )
		return false;
	if ( ( bpp == 16 || bpp == 32 ) && ! ( masks[ 0 ] | masks[ 1 ] | masks[ 2 ] ) )
		return false;

	image.width = (int)width;
	image.height = (int)height;
	image.bitsPerPixel = bpp;
	image.components = masks[ 3 ] ? 4 : 3;
	if ( scanOnly )
		return true;
	if ( TooLarge( width, height ) )
		return false;

	// The palette follows the header (3-byte entries in the OS/2 one).
	const uint8_t* palette = h + headerSize;
	const unsigned entry = headerSize == 12 ? 3 : 4;
	unsigned paletteSize = 0;
	if ( bpp <= 8 )
	{
		paletteSize = colours ? std::min( colours, 1u << bpp ) : ( 1u << bpp );
		if ( (uint64_t)( palette - data ) + (uint64_t)paletteSize * entry > length )
			return false;
	}

	const uint64_t stride = ( ( (uint64_t)width * bpp + 31 ) / 32 ) * 4;
	if ( offBits > length || stride * height > length - offBits )
		return false;

	Allocate( image, (int)width, (int)height, image.components );
	for ( int64_t y = 0; y < height; ++y )
	{
		const uint8_t* in = data + offBits + stride * ( topDown ? y : height - 1 - y );
		uint8_t* out = image.pixels.data() + image.Pitch() * y;
		for ( int64_t x = 0; x < width; ++x, out += image.components )
		{
			if ( bpp <= 8 )
			{
				const unsigned bit = (unsigned)( x * bpp );
				const unsigned index = ( in[ bit / 8 ] >> ( 8 - bpp - bit % 8 ) ) & ( ( 1u << bpp ) - 1 );
				if ( index < paletteSize )
				{
					const uint8_t* c = palette + index * entry;
					out[ 0 ] = c[ 2 ]; out[ 1 ] = c[ 1 ]; out[ 2 ] = c[ 0 ];
				}
				else
					out[ 0 ] = out[ 1 ] = out[ 2 ] = 0;
			}
			else if ( bpp == 24 )
			{
				const uint8_t* c = in + x * 3;
				out[ 0 ] = c[ 2 ]; out[ 1 ] = c[ 1 ]; out[ 2 ] = c[ 0 ];
			}
			else
			{
				const uint32_t v = bpp == 16 ? Get16( in + x * 2 ) : Get32( in + x * 4 );
				out[ 0 ] = Scale( v, masks[ 0 ] );
				out[ 1 ] = Scale( v, masks[ 1 ] );
				out[ 2 ] = Scale( v, masks[ 2 ] );
				if ( image.components == 4 ) out[ 3 ] = Scale( v, masks[ 3 ] );
			}
		}
	}
	return true;
}

// --- WebP (still images) --------------------------------------------------

bool DecodeWebP(const uint8_t* data, size_t length, bool scanOnly, Image& image)
{
	WebPBitstreamFeatures features;
	if ( WebPGetFeatures( data, length, &features ) != VP8_STATUS_OK || features.has_animation )
		return false;
	image.width = features.width;
	image.height = features.height;
	image.components = features.has_alpha ? 4 : 3;
	image.bitsPerPixel = features.has_alpha ? 32 : 24;
	if ( scanOnly )
		return true;
	if ( TooLarge( features.width, features.height ) )
		return false;
	Allocate( image, features.width, features.height, image.components );
	uint8_t* ok = features.has_alpha
		? WebPDecodeRGBAInto( data, length, image.pixels.data(), image.pixels.size(), (int)image.Pitch() )
		: WebPDecodeRGBInto( data, length, image.pixels.data(), image.pixels.size(), (int)image.Pitch() );
	return ok != NULL;
}

// --- TIFF (the first page, through libtiff's RGBA interface) -------------

struct TiffSource
{
	const uint8_t* data;
	toff_t length;
	toff_t offset;
};

tsize_t TiffRead(thandle_t h, tdata_t buffer, tsize_t size)
{
	TiffSource* src = static_cast< TiffSource* >( h );
	const toff_t n = std::min( (toff_t)size, src->length - std::min( src->offset, src->length ) );
	memcpy( buffer, src->data + src->offset, n );
	src->offset += n;
	return (tsize_t)n;
}
tsize_t TiffWrite(thandle_t, tdata_t, tsize_t) { return 0; }
toff_t TiffSeek(thandle_t h, toff_t offset, int whence)
{
	TiffSource* src = static_cast< TiffSource* >( h );
	const toff_t base = whence == SEEK_CUR ? src->offset : whence == SEEK_END ? src->length : 0;
	src->offset = base + offset;
	return src->offset;
}
int TiffClose(thandle_t) { return 0; }
toff_t TiffSize(thandle_t h) { return static_cast< TiffSource* >( h )->length; }
int TiffMap(thandle_t, tdata_t*, toff_t*) { return 0; }
void TiffUnmap(thandle_t, tdata_t, toff_t) {}

bool DecodeTIFF(const uint8_t* data, size_t length, bool scanOnly, Image& image)
{
	static const bool quiet = ( TIFFSetWarningHandler( NULL ), TIFFSetErrorHandler( NULL ), true );
	(void)quiet;

	TiffSource src = { data, (toff_t)length, 0 };
	TIFF* tif = TIFFClientOpen( "memory", "rm", &src, TiffRead, TiffWrite, TiffSeek, TiffClose,
		TiffSize, TiffMap, TiffUnmap );
	if ( ! tif )
		return false;
	struct Closer { TIFF* tif; ~Closer() { TIFFClose( tif ); } } closer = { tif };

	uint32_t width = 0, height = 0;
	uint16_t bits = 1, samples = 1, photometric = PHOTOMETRIC_RGB, extra = 0;
	uint16_t* extraTypes = NULL;
	TIFFGetField( tif, TIFFTAG_IMAGEWIDTH, &width );
	TIFFGetField( tif, TIFFTAG_IMAGELENGTH, &height );
	TIFFGetFieldDefaulted( tif, TIFFTAG_BITSPERSAMPLE, &bits );
	TIFFGetFieldDefaulted( tif, TIFFTAG_SAMPLESPERPIXEL, &samples );
	TIFFGetFieldDefaulted( tif, TIFFTAG_EXTRASAMPLES, &extra, &extraTypes );
	TIFFGetField( tif, TIFFTAG_PHOTOMETRIC, &photometric );
	if ( ! width || ! height )
		return false;

	image.width = (int)width;
	image.height = (int)height;
	image.bitsPerPixel = bits * samples;
	image.greyscale = photometric == PHOTOMETRIC_MINISBLACK || photometric == PHOTOMETRIC_MINISWHITE;
	image.components = extra ? 4 : 3;
	if ( scanOnly )
		return true;
	if ( TooLarge( width, height ) )
		return false;

	std::vector< uint32_t > raster( (size_t)width * height );
	if ( ! TIFFReadRGBAImageOriented( tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0 ) )
		return false;
	Allocate( image, (int)width, (int)height, image.components );
	for ( uint32_t y = 0; y < height; ++y )
	{
		uint8_t* out = image.pixels.data() + image.Pitch() * y;
		const uint32_t* in = raster.data() + (size_t)width * y;
		for ( uint32_t x = 0; x < width; ++x, out += image.components )
		{
			out[ 0 ] = TIFFGetR( in[ x ] );
			out[ 1 ] = TIFFGetG( in[ x ] );
			out[ 2 ] = TIFFGetB( in[ x ] );
			if ( image.components == 4 ) out[ 3 ] = TIFFGetA( in[ x ] );
		}
	}
	return true;
}

std::string Extension(const std::string& path)
{
	const size_t slash = path.find_last_of( '/' );
	const size_t dot = path.find_last_of( '.' );
	if ( dot == std::string::npos || ( slash != std::string::npos && dot < slash ) )
		return std::string();
	std::string ext = path.substr( dot );
	for ( char& c : ext )
		c = (char)tolower( (unsigned char)c );
	return ext;
}

bool OneOf(const std::string& ext, std::initializer_list< const char* > list)
{
	for ( const char* item : list )
		if ( ext == item ) return true;
	return false;
}

} // namespace

bool IsImageType(const std::string& ext)
{
	return OneOf( ext, { ".jpg", ".jpeg", ".jpe", ".jfif", ".png", ".gif", ".bmp", ".dib",
		".webp", ".tif", ".tiff" } );
}

bool IsVideoType(const std::string& ext)
{
	return OneOf( ext, { ".avi", ".divx", ".mpg", ".mpeg", ".mpe", ".m1v", ".m2v", ".vob",
		".wmv", ".asf", ".mp4", ".m4v", ".mov", ".qt", ".mkv", ".webm", ".flv", ".ogv", ".ogm",
		".ts", ".m2ts", ".mts", ".3gp", ".3g2", ".rm", ".rmvb" } );
}

bool IsAudioType(const std::string& ext)
{
	return OneOf( ext, { ".mp3", ".mp2", ".flac", ".m4a", ".m4b", ".aac", ".ogg", ".oga",
		".opus", ".wma", ".wav", ".ape", ".wv", ".mpc", ".aif", ".aiff", ".mka", ".ac3", ".dts" } );
}

bool IsArchiveType(const std::string& ext)
{
	return OneOf( ext, { ".zip", ".7z", ".rar", ".tar", ".tgz", ".tbz", ".tbz2", ".txz",
		".cab", ".iso", ".lzh", ".lha", ".cpio", ".xar" } );
}

bool DecodeImage(const uint8_t* data, size_t length, bool scanOnly, bool partialOk, Image& image)
{
	image = Image();
	if ( ! data || length < 8 )
		return false;
	bool ok = false;
	if ( data[ 0 ] == 0xFF && data[ 1 ] == 0xD8 && data[ 2 ] == 0xFF )
		ok = DecodeJPEG( data, length, scanOnly, partialOk, image );
	else if ( memcmp( data, "\x89PNG", 4 ) == 0 )
		ok = DecodePNG( data, length, scanOnly, image );
	else if ( memcmp( data, "GIF8", 4 ) == 0 )
		ok = DecodeGIF( data, length, scanOnly, image );
	else if ( data[ 0 ] == 'B' && data[ 1 ] == 'M' )
		ok = DecodeBMP( data, length, scanOnly, image );
	else if ( length >= 12 && memcmp( data, "RIFF", 4 ) == 0 && memcmp( data + 8, "WEBP", 4 ) == 0 )
		ok = DecodeWebP( data, length, scanOnly, image );
	else if ( memcmp( data, "II*\0", 4 ) == 0 || memcmp( data, "MM\0*", 4 ) == 0 )
		ok = DecodeTIFF( data, length, scanOnly, image );
	if ( ! ok || image.width <= 0 || image.height <= 0 )
	{
		image = Image();
		return false;
	}
	if ( scanOnly )
		image.pixels.clear();
	return true;
}

bool LoadImageFile(const std::string& path, bool scanOnly, bool partialOk, Image& image)
{
	image = Image();
	const std::string ext = Extension( path );
	if ( IsVideoType( ext ) || IsAudioType( ext ) )
		return GrabPicture( path, scanOnly, image );
	if ( ! IsImageType( ext ) )
		return false;

	std::ifstream file( path, std::ios::binary | std::ios::ate );
	if ( ! file )
		return false;
	const std::streamoff size = file.tellg();
	if ( size <= 0 || size > ( 256 << 20 ) )
		return false;
	std::vector< uint8_t > data( (size_t)size );
	file.seekg( 0 );
	if ( ! file.read( reinterpret_cast< char* >( data.data() ), size ) )
		return false;
	return DecodeImage( data.data(), data.size(), scanOnly, partialOk, image );
}

bool EncodeImage(const Image& image, const std::string& type, int quality, std::vector< uint8_t >& out)
{
	out.clear();
	if ( image.width <= 0 || image.height <= 0 ||
		 ( image.components != 1 && image.components != 3 && image.components != 4 ) ||
		 image.pixels.size() < image.Pitch() * image.height )
		return false;

	std::string ext = type;
	for ( char& c : ext )
		c = (char)tolower( (unsigned char)c );
	if ( ext == ".png" )
		return EncodePNG( image, out );
	if ( ext == ".jpg" || ext == ".jpeg" || ext == ".jpe" || ext == ".jfif" )
	{
		if ( image.components != 4 )
			return EncodeJPEG( image, quality, out );
		// JPEG has no alpha: blend onto white.
		Image rgb;
		Allocate( rgb, image.width, image.height, 3 );
		for ( int y = 0; y < image.height; ++y )
		{
			const uint8_t* in = image.pixels.data() + image.Pitch() * y;
			uint8_t* o = rgb.pixels.data() + rgb.Pitch() * y;
			for ( int x = 0; x < image.width; ++x, in += 4, o += 3 )
				for ( int c = 0; c < 3; ++c )
					o[ c ] = (uint8_t)( ( in[ c ] * in[ 3 ] + 255 * ( 255 - in[ 3 ] ) ) / 255 );
		}
		return EncodeJPEG( rgb, quality, out );
	}
	return false;
}

} // namespace media
