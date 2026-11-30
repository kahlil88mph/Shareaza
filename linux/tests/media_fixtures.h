// Sample files for the media tests (test_media.cpp, test_metadata.cpp):
// images through linux/media's encoders, archives and Office/OpenDocument
// files through libarchive's writer, audio and video through the ffmpeg
// program (those tests are skipped without it).

#pragma once

#include "../media/Media.h"

#include <archive.h>
#include <archive_entry.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace fixtures {

// A gradient: no two neighbouring pixels alike, odd widths pad their rows.
inline media::Image Gradient(int width, int height, int components)
{
	media::Image image;
	image.width = width;
	image.height = height;
	image.components = components;
	image.pixels.assign( image.Pitch() * height, 0 );
	for ( int y = 0; y < height; ++y )
		for ( int x = 0; x < width; ++x )
		{
			uint8_t* p = image.pixels.data() + image.Pitch() * y + x * components;
			p[ 0 ] = (uint8_t)( x * 255 / ( width > 1 ? width - 1 : 1 ) );
			if ( components >= 3 )
			{
				p[ 1 ] = (uint8_t)( y * 255 / ( height > 1 ? height - 1 : 1 ) );
				p[ 2 ] = (uint8_t)( ( x + y ) * 4 );
			}
			if ( components == 4 )
				p[ 3 ] = (uint8_t)( x == 0 ? 0 : 128 + ( y * 127 / ( height > 1 ? height - 1 : 1 ) ) );
		}
	return image;
}

inline std::vector< uint8_t > Encode(const media::Image& image, const char* type, int quality = 90)
{
	std::vector< uint8_t > out;
	media::EncodeImage( image, type, quality, out );
	return out;
}

inline bool WriteFile(const std::string& path, const void* data, size_t size)
{
	std::ofstream f( path, std::ios::binary | std::ios::trunc );
	f.write( static_cast< const char* >( data ), size );
	return (bool)f;
}

inline bool WriteFile(const std::string& path, const std::string& data)
{
	return WriteFile( path, data.data(), data.size() );
}

inline std::string ReadFile(const std::string& path)
{
	std::ifstream f( path, std::ios::binary );
	return std::string( std::istreambuf_iterator< char >( f ), std::istreambuf_iterator< char >() );
}

struct Entry
{
	std::string name;		// ending in '/' for a folder
	std::string data;
};

// An archive: format "zip", "7zip", "pax" (with filter "gzip"...); a
// passphrase encrypts ZIP entries (traditional PKWARE).
inline bool WriteArchive(const std::string& path, const char* format, const std::vector< Entry >& entries,
	const char* filter = NULL, const char* passphrase = NULL)
{
	archive* a = archive_write_new();
	bool ok = archive_write_set_format_by_name( a, format ) == ARCHIVE_OK;
	if ( ok && filter )
		ok = archive_write_add_filter_by_name( a, filter ) == ARCHIVE_OK;
	if ( ok && passphrase )
		ok = archive_write_set_passphrase( a, passphrase ) == ARCHIVE_OK &&
			archive_write_set_options( a, "zip:encryption=zipcrypt" ) == ARCHIVE_OK;
	ok = ok && archive_write_open_filename( a, path.c_str() ) == ARCHIVE_OK;
	for ( const Entry& e : entries )
	{
		if ( ! ok ) break;
		archive_entry* entry = archive_entry_new();
		const bool folder = ! e.name.empty() && e.name.back() == '/';
		archive_entry_set_pathname( entry, e.name.c_str() );
		archive_entry_set_filetype( entry, folder ? AE_IFDIR : AE_IFREG );
		archive_entry_set_perm( entry, folder ? 0755 : 0644 );
		archive_entry_set_size( entry, folder ? 0 : (la_int64_t)e.data.size() );
		ok = archive_write_header( a, entry ) == ARCHIVE_OK;
		if ( ok && ! folder && ! e.data.empty() )
			ok = archive_write_data( a, e.data.data(), e.data.size() ) == (la_ssize_t)e.data.size();
		archive_entry_free( entry );
	}
	ok = archive_write_close( a ) == ARCHIVE_OK && ok;
	archive_write_free( a );
	return ok;
}

// A Word document with its core and application properties.
inline bool WriteDocx(const std::string& path)
{
	const std::string core =
		"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
		"<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
		"xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" "
		"xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
		"<dc:title>Quarterly R\xC3\xA9sum\xC3\xA9</dc:title><dc:subject>Numbers</dc:subject>"
		"<dc:creator>Ada Lovelace</dc:creator><cp:keywords>engines, notes</cp:keywords>"
		"<dc:description>First draft &amp; more</dc:description><cp:revision>7</cp:revision>"
		"<dcterms:created xsi:type=\"dcterms:W3CDTF\">2024-01-01T00:00:00Z</dcterms:created>"
		"</cp:coreProperties>";
	const std::string app =
		"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
		"<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\">"
		"<Application>Microsoft Office Word</Application><Pages>12</Pages><Words>3000</Words>"
		"<AppVersion>16.0000</AppVersion></Properties>";
	return WriteArchive( path, "zip", {
		{ "[Content_Types].xml", "<?xml version=\"1.0\"?><Types/>" },
		{ "docProps/core.xml", core },
		{ "docProps/app.xml", app },
		{ "word/document.xml", "<w:document/>" } } );
}

inline bool WriteOdt(const std::string& path)
{
	const std::string meta =
		"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<office:document-meta xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
		"xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
		"office:version=\"1.3\"><office:meta>"
		"<meta:initial-creator>Grace Hopper</meta:initial-creator><dc:creator>Someone Else</dc:creator>"
		"<dc:title>Compiler Notes</dc:title><dc:subject>COBOL</dc:subject>"
		"<meta:keyword>bugs</meta:keyword><meta:keyword>moths</meta:keyword>"
		"<meta:editing-cycles>3</meta:editing-cycles>"
		"<meta:document-statistic meta:page-count=\"5\" meta:word-count=\"900\"/>"
		"</office:meta></office:document-meta>";
	return WriteArchive( path, "zip", {
		{ "mimetype", "application/vnd.oasis.opendocument.text" },
		{ "meta.xml", meta },
		{ "content.xml", "<office:document-content/>" } } );
}

inline bool HaveFfmpeg()
{
	static const int have = system( "ffmpeg -version >/dev/null 2>&1" ) == 0 ? 1 : 0;
	return have != 0;
}

// ffmpeg with the given arguments, quietly; true if it worked.
inline bool Ffmpeg(const std::string& args)
{
	const std::string command = "ffmpeg -nostdin -hide_banner -loglevel error -y " + args + " >/dev/null 2>&1";
	return system( command.c_str() ) == 0;
}

// A tagged MP3 with cover art (cover.png, 40x30), and a tagged MP3 without.
inline bool WriteMp3(const std::string& dir, const std::string& name, bool cover)
{
	const std::string plain = dir + "/plain-" + name;
	if ( ! Ffmpeg( "-f lavfi -i sine=frequency=440:duration=3 -ac 1 -ar 44100 -c:a libmp3lame -b:a 128k "
			"-metadata title='T\xC3\xABst Song' -metadata artist=Artist -metadata album=Album "
			"-metadata date=2003-05-01 -metadata track=3/12 -metadata genre=Rock '" + plain + "'" ) )
		return false;
	if ( ! cover )
		return rename( plain.c_str(), ( dir + "/" + name ).c_str() ) == 0;
	const std::vector< uint8_t > png = Encode( Gradient( 40, 30, 3 ), ".png" );
	const std::string art = dir + "/cover-art.png";
	if ( ! WriteFile( art, png.data(), png.size() ) )
		return false;
	const bool ok = Ffmpeg( "-i '" + plain + "' -i '" + art + "' -map 0 -map 1 -c copy -id3v2_version 3 "
		"-disposition:v attached_pic '" + dir + "/" + name + "'" );
	remove( plain.c_str() );
	remove( art.c_str() );
	return ok;
}

// A 160x120, 25 fps, 4 second MPEG-4 video, as AVI with the XVID FourCC.
inline bool WriteAvi(const std::string& path)
{
	return Ffmpeg( "-f lavfi -i testsrc=size=160x120:rate=25:duration=4 -c:v mpeg4 -vtag XVID -q:v 5 '" + path + "'" );
}

} // namespace fixtures
