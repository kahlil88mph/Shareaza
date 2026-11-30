// linux/media on its own, without the engine: every image format both ways
// where there is an encoder, hand-made BMP and GIF files, damaged and hostile
// input (truncated at every length, bytes flipped at random), audio and video
// through FFmpeg, and archives through libarchive.

#include "media_fixtures.h"

#include <gif_lib.h>
#include <jpeglib.h>
#include <tiffio.h>
#include <webp/encode.h>

#include <cmath>
#include <cstring>
#include <random>
#include <unistd.h>

using namespace fixtures;

static int g_nFailed = 0, g_nPassed = 0;
#define CHECK(x) do { if ( x ) ++g_nPassed; else { ++g_nFailed; printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )

static std::string g_sDir;

static bool Decode(const std::vector< uint8_t >& data, media::Image& image, bool scanOnly = false, bool partialOk = false)
{
	return media::DecodeImage( data.data(), data.size(), scanOnly, partialOk, image );
}

static double MeanDifference(const media::Image& a, const media::Image& b)
{
	if ( a.width != b.width || a.height != b.height || a.components != b.components )
		return 1e9;
	double total = 0;
	for ( int y = 0; y < a.height; ++y )
		for ( int x = 0; x < a.width * a.components; ++x )
			total += std::abs( (int)a.pixels[ a.Pitch() * y + x ] - (int)b.pixels[ b.Pitch() * y + x ] );
	return total / ( (double)a.width * a.height * a.components );
}

static bool Same(const media::Image& a, const media::Image& b)
{
	return MeanDifference( a, b ) == 0;
}

static const uint8_t* Pixel(const media::Image& image, int x, int y)
{
	return image.pixels.data() + image.Pitch() * y + x * image.components;
}

static std::string Attr(const media::Attributes& attrs, const char* name)
{
	for ( const auto& a : attrs )
		if ( a.first == name ) return a.second;
	return "(none)";
}

// Never crash or read out of bounds (the sanitizer build checks) on any
// prefix of a file, or with random bytes changed.
static void Hostile(const std::vector< uint8_t >& data, const char* name)
{
	media::Image image;
	const size_t step = std::max< size_t >( 1, data.size() / 400 );
	for ( size_t n = 0; n < data.size(); n += step )
	{
		std::vector< uint8_t > part( data.begin(), data.begin() + n );
		media::DecodeImage( part.data(), part.size(), false, true, image );
		media::DecodeImage( part.data(), part.size(), true, false, image );
	}
	std::mt19937 random( 12345 );
	for ( int i = 0; i < 300; ++i )
	{
		std::vector< uint8_t > bad = data;
		for ( int j = 0; j < 1 + i % 8; ++j )
			bad[ random() % bad.size() ] = (uint8_t)random();
		media::DecodeImage( bad.data(), bad.size(), false, true, image );
	}
	printf( "  survived damaged %s\n", name );
	++g_nPassed;
}

static void TestPngJpeg()
{
	const media::Image rgb = Gradient( 37, 23, 3 );		// 111-byte rows, padded to 112
	media::Image out;

	// PNG is lossless in all three layouts
	CHECK( Decode( Encode( rgb, ".png" ), out ) && Same( out, rgb ) && out.bitsPerPixel == 24 && ! out.greyscale );
	const media::Image grey = Gradient( 9, 5, 1 );
	CHECK( Decode( Encode( grey, ".PNG" ), out ) && out.components == 1 && out.greyscale && Same( out, grey ) );
	const media::Image rgba = Gradient( 13, 7, 4 );
	CHECK( Decode( Encode( rgba, ".png" ), out ) && out.components == 4 && Same( out, rgba ) && out.bitsPerPixel == 32 );

	// JPEG: close, not exact
	const std::vector< uint8_t > jpeg = Encode( rgb, ".jpg", 95 );
	CHECK( jpeg.size() > 100 && jpeg[ 0 ] == 0xFF && jpeg[ 1 ] == 0xD8 );
	CHECK( Decode( jpeg, out ) && out.width == 37 && out.height == 23 && out.components == 3 );
	CHECK( MeanDifference( out, rgb ) < 4 );
	CHECK( Encode( rgb, ".jpg", 10 ).size() < jpeg.size() );		// quality matters
	CHECK( Decode( Encode( grey, ".jpeg" ), out ) && out.components == 1 && out.greyscale );
	// JPEG has no alpha: transparent pixels (column 0) come out white (or
	// nearly: chroma subsampling shares colour with the next column)
	CHECK( Decode( Encode( rgba, ".jpg", 100 ), out ) && out.components == 3 );
	CHECK( Pixel( out, 0, 3 )[ 0 ] + Pixel( out, 0, 3 )[ 1 ] + Pixel( out, 0, 3 )[ 2 ] > 3 * 200 );

	// CMYK (print) JPEGs: libjpeg writes the Adobe marker, and Adobe's
	// inverted values, which the decoder expects: 255 is no ink
	{
		jpeg_compress_struct cinfo;
		jpeg_error_mgr jerr;
		cinfo.err = jpeg_std_error( &jerr );
		jpeg_create_compress( &cinfo );
		unsigned char* buffer = NULL;
		unsigned long size = 0;
		jpeg_mem_dest( &cinfo, &buffer, &size );
		cinfo.image_width = 16; cinfo.image_height = 8;
		cinfo.input_components = 4; cinfo.in_color_space = JCS_CMYK;
		jpeg_set_defaults( &cinfo );
		jpeg_set_quality( &cinfo, 100, TRUE );
		jpeg_start_compress( &cinfo, TRUE );
		uint8_t row[ 16 * 4 ];
		for ( int x = 0; x < 16; ++x ) { row[ x * 4 ] = 255; row[ x * 4 + 1 ] = 0; row[ x * 4 + 2 ] = 255; row[ x * 4 + 3 ] = 255; }
		while ( cinfo.next_scanline < cinfo.image_height ) { JSAMPROW r = row; jpeg_write_scanlines( &cinfo, &r, 1 ); }
		jpeg_finish_compress( &cinfo );
		jpeg_destroy_compress( &cinfo );
		std::vector< uint8_t > cmyk( buffer, buffer + size );
		free( buffer );
		CHECK( Decode( cmyk, out ) && out.components == 3 && out.bitsPerPixel == 32 );
		CHECK( Pixel( out, 5, 5 )[ 0 ] > 245 && Pixel( out, 5, 5 )[ 1 ] < 10 && Pixel( out, 5, 5 )[ 2 ] > 245 );	// magenta
	}

	// A scan reads the size only
	CHECK( Decode( jpeg, out, true ) && out.width == 37 && out.height == 23 && out.pixels.empty() );
	CHECK( Decode( Encode( rgb, ".png" ), out, true ) && out.width == 37 && out.pixels.empty() );

	// A truncated JPEG decodes if partial images are acceptable (the
	// download preview case), with grey where it stops
	const media::Image big = Gradient( 200, 200, 3 );
	std::vector< uint8_t > half = Encode( big, ".jpg", 90 );
	half.resize( half.size() / 2 );
	CHECK( Decode( half, out, false, true ) && out.width == 200 && out.height == 200 );
	CHECK( Pixel( out, 100, 199 )[ 0 ] == 0x80 || Pixel( out, 100, 199 )[ 0 ] != Pixel( big, 100, 199 )[ 0 ] );
	CHECK( ! Decode( half, out, false, false ) && out.pixels.empty() );

	// Encoder refusals
	std::vector< uint8_t > none;
	CHECK( ! media::EncodeImage( rgb, ".gif", 90, none ) && none.empty() );
	media::Image empty;
	CHECK( ! media::EncodeImage( empty, ".png", 90, none ) );
	media::Image shortImage = rgb;
	shortImage.pixels.resize( 10 );
	CHECK( ! media::EncodeImage( shortImage, ".jpg", 90, none ) );

	Hostile( Encode( rgb, ".png" ), "PNG" );
	Hostile( jpeg, "JPEG" );
}

static void Put16(std::vector< uint8_t >& v, unsigned x) { v.push_back( x & 0xFF ); v.push_back( ( x >> 8 ) & 0xFF ); }
static void Put32(std::vector< uint8_t >& v, uint32_t x) { Put16( v, x & 0xFFFF ); Put16( v, x >> 16 ); }

// BITMAPFILEHEADER + a header of the given size (40, or 108 for V4)
static std::vector< uint8_t > BmpHeader(int width, int height, unsigned bpp, unsigned compression,
	unsigned headerSize, unsigned colours, size_t extra)
{
	std::vector< uint8_t > v;
	v.push_back( 'B' ); v.push_back( 'M' );
	Put32( v, 0 );			// file size: not checked
	Put32( v, 0 );
	Put32( v, (uint32_t)( 14 + headerSize + extra ) );
	Put32( v, headerSize );
	Put32( v, (uint32_t)width );
	Put32( v, (uint32_t)height );
	Put16( v, 1 );
	Put16( v, bpp );
	Put32( v, compression );
	Put32( v, 0 ); Put32( v, 2835 ); Put32( v, 2835 );
	Put32( v, colours ); Put32( v, 0 );
	while ( v.size() < 14 + headerSize ) v.push_back( 0 );
	return v;
}

static void TestBmp()
{
	media::Image out;

	// 24 bits, bottom-up, 5x3: rows of 15 bytes padded to 16
	std::vector< uint8_t > bmp = BmpHeader( 5, 3, 24, 0, 40, 0, 0 );
	for ( int row = 2; row >= 0; --row )		// stored bottom row first
	{
		for ( int x = 0; x < 5; ++x )
		{
			bmp.push_back( (uint8_t)( 10 * x ) );		// B
			bmp.push_back( (uint8_t)( 100 + row ) );	// G
			bmp.push_back( (uint8_t)( 200 + x ) );		// R
		}
		bmp.push_back( 0 );
	}
	CHECK( Decode( bmp, out ) && out.width == 5 && out.height == 3 && out.components == 3 && out.bitsPerPixel == 24 );
	CHECK( Pixel( out, 0, 0 )[ 0 ] == 200 && Pixel( out, 0, 0 )[ 1 ] == 100 && Pixel( out, 0, 0 )[ 2 ] == 0 );
	CHECK( Pixel( out, 4, 2 )[ 0 ] == 204 && Pixel( out, 4, 2 )[ 1 ] == 102 && Pixel( out, 4, 2 )[ 2 ] == 40 );
	Hostile( bmp, "BMP" );
	std::vector< uint8_t > cut( bmp.begin(), bmp.end() - 4 );
	CHECK( ! Decode( cut, out ) );				// pixel data missing
	CHECK( Decode( cut, out, true ) && out.width == 5 );	// the header alone scans

	// 8 bits with a two-colour palette, top-down (negative height)
	bmp = BmpHeader( 3, -2, 8, 0, 40, 2, 8 );
	Put32( bmp, 0x00112233 );			// palette: BGRx
	Put32( bmp, 0x00AABBCC );
	for ( int i = 0; i < 2; ++i ) { bmp.push_back( 0 ); bmp.push_back( 1 ); bmp.push_back( i ); bmp.push_back( 0 ); }
	CHECK( Decode( bmp, out ) && out.width == 3 && out.height == 2 && out.bitsPerPixel == 8 );
	CHECK( Pixel( out, 0, 0 )[ 0 ] == 0x11 && Pixel( out, 0, 0 )[ 2 ] == 0x33 );
	CHECK( Pixel( out, 1, 0 )[ 0 ] == 0xAA && Pixel( out, 1, 0 )[ 1 ] == 0xBB );
	CHECK( Pixel( out, 2, 1 )[ 0 ] == 0xAA && Pixel( out, 2, 0 )[ 0 ] == 0x11 );

	// 1 bit: 9 pixels in two bytes, padded to 4
	bmp = BmpHeader( 9, 1, 1, 0, 40, 0, 8 );
	Put32( bmp, 0x00000000 );
	Put32( bmp, 0x00FFFFFF );
	bmp.push_back( 0xA0 ); bmp.push_back( 0x80 ); bmp.push_back( 0 ); bmp.push_back( 0 );
	CHECK( Decode( bmp, out ) && out.width == 9 && Pixel( out, 0, 0 )[ 0 ] == 255 && Pixel( out, 1, 0 )[ 0 ] == 0 &&
		Pixel( out, 2, 0 )[ 0 ] == 255 && Pixel( out, 8, 0 )[ 0 ] == 255 && Pixel( out, 7, 0 )[ 0 ] == 0 );

	// 32 bits with bit fields and alpha (a V4 header)
	bmp = BmpHeader( 2, 1, 32, 3, 108, 0, 0 );
	const uint32_t masks[ 4 ] = { 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000 };
	for ( int i = 0; i < 4; ++i ) memcpy( &bmp[ 14 + 40 + i * 4 ], &masks[ i ], 4 );
	Put32( bmp, 0x80102030 );
	Put32( bmp, 0xFF405060 );
	CHECK( Decode( bmp, out ) && out.components == 4 );
	CHECK( Pixel( out, 0, 0 )[ 0 ] == 0x10 && Pixel( out, 0, 0 )[ 2 ] == 0x30 && Pixel( out, 0, 0 )[ 3 ] == 0x80 );
	CHECK( Pixel( out, 1, 0 )[ 3 ] == 0xFF );

	// 16 bits, 5-5-5
	bmp = BmpHeader( 1, 1, 16, 0, 40, 0, 0 );
	Put16( bmp, 0x7C00 ); Put16( bmp, 0 );
	CHECK( Decode( bmp, out ) && Pixel( out, 0, 0 )[ 0 ] == 255 && Pixel( out, 0, 0 )[ 1 ] == 0 );

	// Not supported: run-length encoding
	bmp = BmpHeader( 4, 4, 8, 1, 40, 0, 1024 );
	bmp.resize( bmp.size() + 1100 );
	CHECK( ! Decode( bmp, out ) );

	// Too large to decode, still scannable
	bmp = BmpHeader( 60000, 60000, 24, 0, 40, 0, 0 );
	bmp.resize( bmp.size() + 64 );
	CHECK( ! Decode( bmp, out ) );
	CHECK( Decode( bmp, out, true ) && out.width == 60000 && out.height == 60000 );
}

static int GifWrite(GifFileType* gif, const GifByteType* data, int length)
{
	auto* out = static_cast< std::vector< uint8_t >* >( gif->UserData );
	out->insert( out->end(), data, data + length );
	return length;
}

// A 6x4 screen, a 3x2 frame at (2,1) with colour 0 transparent.
static std::vector< uint8_t > MakeGif(bool transparent)
{
	std::vector< uint8_t > out;
	int error = 0;
	GifFileType* gif = EGifOpen( &out, GifWrite, &error );
	GifColorType colours[ 4 ] = { { 0, 0, 0 }, { 255, 0, 0 }, { 0, 255, 0 }, { 10, 20, 30 } };
	ColorMapObject* map = GifMakeMapObject( 4, colours );
	EGifPutScreenDesc( gif, 6, 4, 2, 3, map );
	if ( transparent )
	{
		GraphicsControlBlock gcb = { DISPOSAL_UNSPECIFIED, false, 0, 0 };
		GifByteType ext[ 4 ];
		const size_t n = EGifGCBToExtension( &gcb, ext );
		EGifPutExtension( gif, GRAPHICS_EXT_FUNC_CODE, (int)n, ext );
	}
	EGifPutImageDesc( gif, 2, 1, 3, 2, false, NULL );
	GifPixelType row1[ 3 ] = { 1, 2, 0 }, row2[ 3 ] = { 2, 1, 1 };
	EGifPutLine( gif, row1, 3 );
	EGifPutLine( gif, row2, 3 );
	EGifCloseFile( gif, &error );
	GifFreeMapObject( map );
	return out;
}

static void TestGif()
{
	media::Image out;
	std::vector< uint8_t > gif = MakeGif( true );
	CHECK( gif.size() > 20 && memcmp( gif.data(), "GIF8", 4 ) == 0 );
	CHECK( Decode( gif, out ) && out.width == 6 && out.height == 4 && out.components == 4 && out.bitsPerPixel == 2 );
	CHECK( Pixel( out, 0, 0 )[ 3 ] == 0 );						// outside the frame
	CHECK( Pixel( out, 2, 1 )[ 0 ] == 255 && Pixel( out, 2, 1 )[ 3 ] == 255 );	// red
	CHECK( Pixel( out, 3, 1 )[ 1 ] == 255 );					// green
	CHECK( Pixel( out, 4, 1 )[ 3 ] == 0 );						// transparent
	CHECK( Pixel( out, 3, 2 )[ 0 ] == 255 && Pixel( out, 3, 2 )[ 3 ] == 255 );
	// Without transparency: RGB, the background (colour 3) around the frame
	CHECK( Decode( MakeGif( false ), out ) && out.components == 3 );
	CHECK( Pixel( out, 0, 0 )[ 0 ] == 10 && Pixel( out, 0, 0 )[ 2 ] == 30 && Pixel( out, 4, 1 )[ 0 ] == 0 );
	CHECK( Decode( gif, out, true ) && out.width == 6 && out.pixels.empty() );
	Hostile( gif, "GIF" );
}

static void TestWebpTiff()
{
	media::Image out;
	const media::Image rgb = Gradient( 31, 17, 3 );
	const media::Image rgba = Gradient( 31, 17, 4 );

	uint8_t* data = NULL;
	size_t size = WebPEncodeRGB( rgb.pixels.data(), rgb.width, rgb.height, (int)rgb.Pitch(), 95, &data );
	std::vector< uint8_t > webp( data, data + size );
	WebPFree( data );
	CHECK( Decode( webp, out ) && out.width == 31 && out.components == 3 && MeanDifference( out, rgb ) < 6 );
	size = WebPEncodeLosslessRGBA( rgba.pixels.data(), rgba.width, rgba.height, (int)rgba.Pitch(), &data );
	std::vector< uint8_t > lossless( data, data + size );
	WebPFree( data );
	CHECK( Decode( lossless, out ) && out.components == 4 && out.bitsPerPixel == 32 );
	// lossless, apart from the colour under fully transparent pixels
	bool same = true;
	for ( int y = 0; y < rgba.height; ++y )
		for ( int x = 1; x < rgba.width; ++x )
			same &= memcmp( Pixel( out, x, y ), Pixel( rgba, x, y ), 4 ) == 0;
	CHECK( same );
	Hostile( webp, "WebP" );

	const std::string path = g_sDir + "/sample.tif";
	TIFFSetWarningHandler( NULL );
	TIFF* tif = TIFFOpen( path.c_str(), "w" );
	TIFFSetField( tif, TIFFTAG_IMAGEWIDTH, rgb.width );
	TIFFSetField( tif, TIFFTAG_IMAGELENGTH, rgb.height );
	TIFFSetField( tif, TIFFTAG_BITSPERSAMPLE, 8 );
	TIFFSetField( tif, TIFFTAG_SAMPLESPERPIXEL, 3 );
	TIFFSetField( tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB );
	TIFFSetField( tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG );
	TIFFSetField( tif, TIFFTAG_COMPRESSION, COMPRESSION_LZW );
	TIFFSetField( tif, TIFFTAG_ROWSPERSTRIP, 4 );
	for ( int y = 0; y < rgb.height; ++y )
		TIFFWriteScanline( tif, const_cast< uint8_t* >( Pixel( rgb, 0, y ) ), y, 0 );
	TIFFClose( tif );
	const std::string file = ReadFile( path );
	const std::vector< uint8_t > tiff( file.begin(), file.end() );
	CHECK( Decode( tiff, out ) && out.components == 3 && out.bitsPerPixel == 24 && Same( out, rgb ) );
	CHECK( media::LoadImageFile( path, false, false, out ) && Same( out, rgb ) );
	Hostile( tiff, "TIFF" );
}

static void TestFiles()
{
	media::Image out;
	const std::vector< uint8_t > png = Encode( Gradient( 20, 10, 3 ), ".png" );
	CHECK( WriteFile( g_sDir + "/picture.PNG", png.data(), png.size() ) );
	CHECK( WriteFile( g_sDir + "/picture.txt", png.data(), png.size() ) );
	CHECK( WriteFile( g_sDir + "/misnamed.jpg", png.data(), png.size() ) );
	CHECK( media::LoadImageFile( g_sDir + "/picture.PNG", false, false, out ) && out.width == 20 && out.height == 10 );
	CHECK( ! media::LoadImageFile( g_sDir + "/picture.txt", false, false, out ) );	// not a picture type: not read
	CHECK( media::LoadImageFile( g_sDir + "/misnamed.jpg", false, false, out ) && out.width == 20 );	// by content
	CHECK( ! media::LoadImageFile( g_sDir + "/missing.png", false, false, out ) );
	CHECK( ! media::LoadImageFile( g_sDir, false, false, out ) );

	// Garbage and nothing
	const std::vector< uint8_t > junk( 1000, 0x5A );
	CHECK( ! Decode( junk, out ) && out.width == 0 );
	CHECK( ! media::DecodeImage( NULL, 0, false, false, out ) );
	CHECK( ! media::DecodeImage( junk.data(), 3, false, false, out ) );

	CHECK( media::IsImageType( ".jpeg" ) && media::IsVideoType( ".mkv" ) && media::IsAudioType( ".flac" ) &&
		media::IsArchiveType( ".7z" ) && ! media::IsImageType( ".txt" ) && ! media::IsArchiveType( ".docx" ) );
}

static void TestAudioVideo()
{
	if ( ! HaveFfmpeg() )
	{
		printf( "  skipped audio and video: no ffmpeg program\n" );
		return;
	}
	media::Attributes attrs;
	media::Image out;

	CHECK( WriteMp3( g_sDir, "song.mp3", true ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/song.mp3", attrs ) == "audio" );
	CHECK( Attr( attrs, "title" ) == "T\xC3\xABst Song" );
	CHECK( Attr( attrs, "artist" ) == "Artist" && Attr( attrs, "album" ) == "Album" && Attr( attrs, "genre" ) == "Rock" );
	CHECK( Attr( attrs, "track" ) == "3" && Attr( attrs, "year" ) == "2003" );
	CHECK( Attr( attrs, "seconds" ) == "3" && Attr( attrs, "bitrate" ) == "128" );
	CHECK( Attr( attrs, "sampleRate" ) == "44100" && Attr( attrs, "channels" ) == "1" );
	// Its cover art is its picture
	CHECK( media::LoadImageFile( g_sDir + "/song.mp3", false, false, out ) && out.width == 40 && out.height == 30 );
	CHECK( MeanDifference( out, Gradient( 40, 30, 3 ) ) < 2 );
	CHECK( media::LoadImageFile( g_sDir + "/song.mp3", true, false, out ) && out.width == 40 && out.pixels.empty() );

	// No cover: no picture
	CHECK( WriteMp3( g_sDir, "bare.mp3", false ) );
	CHECK( ! media::LoadImageFile( g_sDir + "/bare.mp3", false, false, out ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/bare.mp3", attrs ) == "audio" && Attr( attrs, "album" ) == "Album" );

	// Ogg Opus keeps its tags on the stream
	CHECK( Ffmpeg( "-f lavfi -i sine=duration=2 -c:a libopus -b:a 64k -metadata title=Opus "
		"-metadata ARTIST=Someone '" + g_sDir + "/voice.opus'" ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/voice.opus", attrs ) == "audio" );
	CHECK( Attr( attrs, "title" ) == "Opus" && Attr( attrs, "artist" ) == "Someone" && Attr( attrs, "seconds" ) == "2" );
	CHECK( Attr( attrs, "sampleRate" ) == "48000" );

	CHECK( Ffmpeg( "-f lavfi -i sine=duration=1 -ac 2 -c:a flac -metadata album_artist=Band "
		"-metadata disc=2/2 '" + g_sDir + "/track.flac'" ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/track.flac", attrs ) == "audio" );
	CHECK( Attr( attrs, "albumArtist" ) == "Band" && Attr( attrs, "disc" ) == "2" && Attr( attrs, "channels" ) == "2" );

	// Video: AVI names its codec by FourCC
	CHECK( WriteAvi( g_sDir + "/clip.avi" ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/clip.avi", attrs ) == "video" );
	CHECK( Attr( attrs, "width" ) == "160" && Attr( attrs, "height" ) == "120" );
	CHECK( Attr( attrs, "codec" ) == "XVID" && Attr( attrs, "frameRate" ) == "25.00" );
	CHECK( Attr( attrs, "minutes" ) == "0.067" );
	// A frame from it: testsrc is colourful, so not one flat colour
	CHECK( media::LoadImageFile( g_sDir + "/clip.avi", false, false, out ) && out.width == 160 && out.height == 120 );
	bool varied = false;
	for ( size_t i = 3; i < out.pixels.size() && ! varied; i += 3 )
		varied = out.pixels[ i ] != out.pixels[ 0 ];
	CHECK( varied );

	// Elsewhere by codec name, with the title
	CHECK( Ffmpeg( "-f lavfi -i testsrc=size=64x48:rate=30:duration=2 -f lavfi -i sine=duration=2 "
		"-c:v libx264 -pix_fmt yuv420p -c:a aac -metadata title=Clip -metadata date=1999 '" + g_sDir + "/movie.mkv'" ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/movie.mkv", attrs ) == "video" );
	CHECK( Attr( attrs, "codec" ) == "H264" && Attr( attrs, "title" ) == "Clip" && Attr( attrs, "year" ) == "1999" );
	CHECK( Attr( attrs, "frameRate" ) == "30.00" && Attr( attrs, "width" ) == "64" );
	CHECK( media::LoadImageFile( g_sDir + "/movie.mkv", false, false, out ) && out.width == 64 && out.height == 48 );

	// Not media at all
	CHECK( WriteFile( g_sDir + "/fake.mp4", std::string( 5000, 'x' ) ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/fake.mp4", attrs ).empty() && attrs.empty() );
	CHECK( ! media::LoadImageFile( g_sDir + "/fake.mp4", false, false, out ) );
	CHECK( media::ReadMediaInfo( g_sDir + "/missing.mp3", attrs ).empty() );
}

static void TestArchives()
{
	media::Attributes attrs;
	const std::vector< Entry > entries = {
		{ "a.txt", "hello" },
		{ "Docs/", "" },
		{ "Docs/b.txt", std::string( 1000, 'b' ) },
		{ "Docs/Sub/c.txt", "c" },
		{ "Empty/", "" },
		{ "docs/d.txt", "dd" },		// the same folder in another case
	};

	for ( const char* format : { "zip", "7zip" } )
	{
		const std::string path = g_sDir + "/bundle." + ( format[ 0 ] == 'z' ? "zip" : "7z" );
		CHECK( WriteArchive( path, format, entries ) );
		CHECK( media::ReadArchiveInfo( path, attrs ) );
		CHECK( Attr( attrs, "files" ) == "a.txt, b.txt, c.txt, d.txt" );
		CHECK( Attr( attrs, "folders" ) == "Docs, Sub, Empty" );
		CHECK( Attr( attrs, "unpackedsize" ) == "1008" );
		CHECK( Attr( attrs, "encrypted" ) == "(none)" );
	}

	CHECK( WriteArchive( g_sDir + "/bundle.tgz", "pax", entries, "gzip" ) );
	CHECK( media::ReadArchiveInfo( g_sDir + "/bundle.tgz", attrs ) && Attr( attrs, "files" ) == "a.txt, b.txt, c.txt, d.txt" );

	// Encrypted entries
	CHECK( WriteArchive( g_sDir + "/secret.zip", "zip", { { "plans.txt", "secret plans" } }, NULL, "pass" ) );
	CHECK( media::ReadArchiveInfo( g_sDir + "/secret.zip", attrs ) );
	CHECK( Attr( attrs, "encrypted" ) == "true" && Attr( attrs, "files" ) == "plans.txt" );

	// Long lists stop short of 128 characters, then ", ..."
	std::vector< Entry > many;
	for ( int i = 0; i < 100; ++i )
		many.push_back( { "folder" + std::to_string( i ) + "/file-number-" + std::to_string( i ) + ".dat", "x" } );
	CHECK( WriteArchive( g_sDir + "/many.zip", "zip", many ) );
	CHECK( media::ReadArchiveInfo( g_sDir + "/many.zip", attrs ) );
	const std::string files = Attr( attrs, "files" );
	CHECK( files.size() <= 128 && files.size() > 100 && files.compare( files.size() - 5, 5, ", ..." ) == 0 );
	CHECK( files.compare( 0, 33, "file-number-0.dat, file-number-1." ) == 0 );
	CHECK( Attr( attrs, "folders" ).size() <= 128 && Attr( attrs, "unpackedsize" ) == "100" );

	// Not archives
	CHECK( WriteFile( g_sDir + "/fake.zip", std::string( 3000, 'z' ) ) );
	CHECK( ! media::ReadArchiveInfo( g_sDir + "/fake.zip", attrs ) && attrs.empty() );
	CHECK( ! media::ReadArchiveInfo( g_sDir + "/missing.zip", attrs ) );
	std::string zip = ReadFile( g_sDir + "/bundle.zip" );
	for ( size_t n = 0; n < zip.size(); n += 7 )
	{
		CHECK( WriteFile( g_sDir + "/cut.zip", zip.substr( 0, n ) ) );
		media::ReadArchiveInfo( g_sDir + "/cut.zip", attrs );		// anything but a crash
	}

	// Single members
	std::string data;
	CHECK( media::ReadZipMember( g_sDir + "/bundle.zip", "Docs/b.txt", data ) && data == std::string( 1000, 'b' ) );
	CHECK( ! media::ReadZipMember( g_sDir + "/bundle.zip", "nope.txt", data ) );
	CHECK( ! media::ReadZipMember( g_sDir + "/bundle.zip", "Docs/b.txt", data, 999 ) );	// over the limit
	CHECK( ! media::ReadZipMember( g_sDir + "/fake.zip", "a.txt", data ) );
}

int main()
{
	char szDir[] = "/tmp/shareaza-media-XXXXXX";
	if ( ! mkdtemp( szDir ) ) return 2;
	g_sDir = szDir;

	TestPngJpeg();
	TestBmp();
	TestGif();
	TestWebpTiff();
	TestFiles();
	TestAudioVideo();
	TestArchives();

	const std::string sCommand = "rm -rf " + g_sDir;
	if ( system( sCommand.c_str() ) != 0 ) printf( "could not remove %s\n", szDir );
	printf( "media: %d passed, %d failed\n", g_nPassed, g_nFailed );
	return g_nFailed ? 1 : 0;
}
