//
// MediaArchive.cpp (Linux engine host): archives through libarchive. Lists
// them as the ZIPBuilder, 7ZipBuilder and RARBuilder plugins do, and reads
// single members of the ZIP containers that Office and OpenDocument files are
// (for the DocumentReader plugin's work).
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "Media.h"

#include <cctype>
#include <set>

#include <archive.h>
#include <archive_entry.h>

namespace media {

namespace {

// The plugins' limits: each list stops short of 128 characters, then ", ...".
const size_t MaxList = 128;

size_t Characters(const std::string& s)
{
	size_t n = 0;
	for ( unsigned char c : s )
		if ( ( c & 0xC0 ) != 0x80 ) ++n;
	return n;
}

struct List
{
	std::string text;
	bool more = false;
	void Add(const std::string& name)
	{
		if ( more ) return;
		if ( Characters( text ) + Characters( name ) <= MaxList - 5 )
		{
			if ( ! text.empty() ) text += ", ";
			text += name;
		}
		else
			more = true;
	}
	std::string Result() const { return more && ! text.empty() ? text + ", ..." : text; }
};

std::string Lower(std::string s)
{
	for ( char& c : s ) c = (char)tolower( (unsigned char)c );
	return s;
}

struct Reader
{
	archive* a = archive_read_new();
	~Reader() { archive_read_free( a ); }
};

} // namespace

bool ReadArchiveInfo(const std::string& path, Attributes& attrs)
{
	attrs.clear();
	Reader r;
	if ( ! r.a )
		return false;
	archive_read_support_filter_all( r.a );
	archive_read_support_format_all( r.a );
	if ( archive_read_open_filename( r.a, path.c_str(), 65536 ) != ARCHIVE_OK )
		return false;

	List files, folders;
	std::set< std::string > seenFolders;
	bool encrypted = false, any = false, failed = false;
	unsigned long long unpacked = 0;

	auto addFolder = [&]( const std::string& name )
	{
		if ( ! name.empty() && seenFolders.insert( Lower( name ) ).second )
			folders.Add( name );
	};

	for ( unsigned entries = 0; entries < 1000000; ++entries )
	{
		archive_entry* entry = NULL;
		const int result = archive_read_next_header( r.a, &entry );
		if ( result == ARCHIVE_EOF )
			break;
		if ( result < ARCHIVE_WARN )
		{
			failed = true;
			break;
		}
		any = true;

		if ( archive_entry_is_encrypted( entry ) )
			encrypted = true;

		const char* utf8 = archive_entry_pathname_utf8( entry );
		std::string name = utf8 ? utf8 : archive_entry_pathname( entry ) ? archive_entry_pathname( entry ) : "";
		for ( char& c : name ) if ( c == '\\' ) c = '/';
		bool folder = archive_entry_filetype( entry ) == AE_IFDIR;
		while ( ! name.empty() && name.back() == '/' )
		{
			name.pop_back();
			folder = true;
		}

		// Every folder on the way, then the entry's own name.
		size_t start = 0;
		for ( size_t slash; ( slash = name.find( '/', start ) ) != std::string::npos; start = slash + 1 )
			addFolder( name.substr( start, slash - start ) );
		const std::string leaf = name.substr( start );
		if ( folder )
			addFolder( leaf );
		else if ( ! leaf.empty() )
		{
			files.Add( leaf );
			if ( archive_entry_size_is_set( entry ) && archive_entry_size( entry ) > 0 )
				unpacked += (unsigned long long)archive_entry_size( entry );
		}
	}

	// Encrypted headers (RAR, 7-Zip) stop the listing at once.
	if ( archive_read_has_encrypted_entries( r.a ) > 0 )
		encrypted = true;
	if ( ! any && ! encrypted )
		return false;
	(void)failed;	// a damaged tail still lists what came before it

	if ( ! files.Result().empty() ) attrs.emplace_back( "files", files.Result() );
	if ( ! folders.Result().empty() ) attrs.emplace_back( "folders", folders.Result() );
	if ( encrypted ) attrs.emplace_back( "encrypted", "true" );
	if ( unpacked ) attrs.emplace_back( "unpackedsize", std::to_string( unpacked ) );
	return true;
}

bool ReadZipMember(const std::string& path, const std::string& name, std::string& out, size_t maxSize)
{
	out.clear();
	Reader r;
	if ( ! r.a )
		return false;
	archive_read_support_format_zip( r.a );
	if ( archive_read_open_filename( r.a, path.c_str(), 65536 ) != ARCHIVE_OK )
		return false;

	archive_entry* entry = NULL;
	for ( unsigned entries = 0; entries < 100000; ++entries )
	{
		if ( archive_read_next_header( r.a, &entry ) != ARCHIVE_OK )
			return false;
		const char* member = archive_entry_pathname( entry );
		if ( ! member || name != member )
			continue;
		char buffer[ 65536 ];
		for ( ;; )
		{
			const la_ssize_t n = archive_read_data( r.a, buffer, sizeof( buffer ) );
			if ( n < 0 )
				return false;
			if ( n == 0 )
				return true;
			if ( out.size() + (size_t)n > maxSize )
				return false;
			out.append( buffer, (size_t)n );
		}
	}
	return false;
}

} // namespace media
