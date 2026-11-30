// The engine over linux/media: CImageFile (decoding, the thumbnail path's
// EnsureRGB/FitTo/SaveToMemory, saving to files), then the library builder
// on a real library folder: pictures, audio, video, archives and Office and
// OpenDocument files get their metadata (validated against the schemas) and
// thumbnails in the thumbnail cache, as the Windows plugins give them.
// Nothing goes on the network.

#include "StdAfx.h"
#include "Shareaza.h"
#include "Settings.h"
#include "ImageFile.h"
#include "Library.h"
#include "LibraryBuilder.h"
#include "LibraryFolders.h"
#include "LibraryMaps.h"
#include "SharedFile.h"
#include "Schema.h"
#include "SchemaCache.h"
#include "ThumbCache.h"
#include "XML.h"

#include "media_fixtures.h"

#include <sys/stat.h>
#include <unistd.h>

using namespace fixtures;

static int g_nFailed = 0, g_nPassed = 0;
#define CHECK(x) do { if ( x ) ++g_nPassed; else { ++g_nFailed; printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )

static CString Engine(const std::string& sPath)
{
	return compat::ToEnginePath( sPath.c_str() );
}

static void TestImageFile(const std::string& sDir)
{
	const std::vector< uint8_t > png = Encode( Gradient( 300, 200, 4 ), ".png" );
	CImageFile image;
	CHECK( image.LoadFromMemory( _T(".png"), png.data(), (DWORD)png.size() ) );
	CHECK( image.IsLoaded() && image.m_bScanned && image.m_nWidth == 300 && image.m_nHeight == 200 && image.m_nComponents == 4 );
	CHECK( image.GetSerialSize() == 12 + 300 * 4 * 200 );

	// The thumbnail path: RGB, fit into 128x128, JPEG
	CHECK( image.EnsureRGB() && image.m_nComponents == 3 );
	CHECK( image.m_pImage[ 0 ] == 255 && image.m_pImage[ 1 ] == 255 );		// transparent column 0 on white
	CHECK( image.FitTo( THUMB_STORE_SIZE, THUMB_STORE_SIZE ) && image.m_nWidth == 128 && image.m_nHeight == 85 );
	LPBYTE pBuffer = NULL;
	DWORD nLength = 0;
	CHECK( image.SaveToMemory( _T(".jpg"), 75, &pBuffer, &nLength ) && pBuffer && nLength > 200 );
	CImageFile back;
	CHECK( back.LoadFromMemory( _T(".jpg"), pBuffer, nLength ) && back.m_nWidth == 128 && back.m_nHeight == 85 );
	delete [] pBuffer;
	CHECK( ! image.SaveToMemory( _T(".gif"), 75, &pBuffer, &nLength ) && ! pBuffer && ! nLength );

	// Scanning only
	CHECK( back.LoadFromMemory( _T(".png"), png.data(), (DWORD)png.size(), TRUE ) );
	CHECK( back.m_bScanned && ! back.IsLoaded() && back.m_nWidth == 300 && back.m_nComponents == 4 );
	CHECK( ! back.LoadFromMemory( _T(".png"), "nonsense", 8 ) && ! back.m_bScanned && back.m_nWidth == 0 );

	// Files by engine path; the format follows the extension
	const CString strPng = Engine( sDir + "/saved image.png" );
	DWORD nSaved = 0;
	CHECK( image.SaveToFile( strPng, 100, &nSaved ) && nSaved > 0 );
	CHECK( back.LoadFromFile( strPng ) && back.m_nWidth == 128 && back.m_nComponents == 3 );
	CHECK( memcmp( back.m_pImage, image.m_pImage, ( 128 * 3 + 3 ) / 4 * 4 * 85 ) == 0 );	// PNG: exact
	CHECK( ReadFile( sDir + "/saved image.png" ).compare( 0, 4, "\x89PNG" ) == 0 );
	CHECK( image.SaveToFile( Engine( sDir + "/saved.jpg" ), 50 ) );
	CHECK( ReadFile( sDir + "/saved.jpg" ).compare( 0, 2, "\xFF\xD8" ) == 0 );
	CHECK( ! image.SaveToFile( Engine( sDir + "/no/such/folder.png" ), 50 ) );
	CHECK( ! back.LoadFromFile( Engine( sDir + "/missing.png" ) ) && ! back.IsLoaded() );

	// The thumbnail cache (SQLite) by a name that is not ASCII
	const std::string sThumbed = sDir + "/\xC3\xA9t\xC3\xA9 \xE2\x98\x80.png";
	CHECK( WriteFile( sThumbed, png.data(), png.size() ) );
	CHECK( CThumbCache::Cache( Engine( sThumbed ) ) );
	CHECK( back.LoadFromMemory( _T(".png"), "nonsense", 8 ) == FALSE );
	CHECK( CThumbCache::Load( Engine( sThumbed ), &back ) && back.m_nWidth == 128 && back.m_nHeight == 85 );
	CHECK( ! CThumbCache::Load( Engine( sDir + "/saved.jpg" ), &back ) );		// never cached
	CThumbCache::Delete( Engine( sThumbed ) );
	CHECK( ! CThumbCache::Load( Engine( sThumbed ), &back ) );

	// Resampling keeps the colours
	CImageFile flat;
	media::Image red = Gradient( 50, 50, 3 );
	for ( int y = 0; y < red.height; ++y )
		for ( int x = 0; x < red.width; ++x )
		{
			uint8_t* p = red.pixels.data() + red.Pitch() * y + x * 3;
			p[ 0 ] = 200; p[ 1 ] = 10; p[ 2 ] = 20;
		}
	const std::vector< uint8_t > redPng = Encode( red, ".png" );
	CHECK( flat.LoadFromMemory( _T(".png"), redPng.data(), (DWORD)redPng.size() ) && flat.Resample( 7, 3 ) );
	CHECK( flat.m_nWidth == 7 && flat.m_pImage[ 0 ] == 200 && flat.m_pImage[ 1 ] == 10 && flat.m_pImage[ 2 ] == 20 );
	CHECK( flat.SwapRGB() && flat.m_pImage[ 0 ] == 20 && flat.m_pImage[ 2 ] == 200 );

	// Greyscale to RGB
	const std::vector< uint8_t > grey = Encode( Gradient( 10, 4, 1 ), ".png" );
	CHECK( flat.LoadFromMemory( _T(".png"), grey.data(), (DWORD)grey.size() ) && flat.m_nComponents == 1 );
	CHECK( flat.EnsureRGB() && flat.m_nComponents == 3 && flat.m_pImage[ 27 ] == flat.m_pImage[ 28 ] );
}

static CString Attribute(const CLibraryFile* pFile, LPCTSTR pszName)
{
	return pFile && pFile->m_pMetadata ? pFile->m_pMetadata->GetAttributeValue( pszName ) : CString( _T("(none)") );
}

static bool IsSchema(const CLibraryFile* pFile, LPCTSTR pszURI)
{
	return pFile && pFile->m_pSchema && pFile->m_pSchema->CheckURI( pszURI );
}

static void TestLibrary(const std::string& sHome)
{
	const std::string sDir = sHome + "/Shared Stuff";
	mkdir( sDir.c_str(), 0700 );
	const bool bAV = HaveFfmpeg();

	const std::vector< uint8_t > png = Encode( Gradient( 300, 200, 3 ), ".png" );
	CHECK( WriteFile( sDir + "/picture.png", png.data(), png.size() ) );
	const std::vector< uint8_t > grey = Encode( Gradient( 64, 64, 1 ), ".jpg" );
	CHECK( WriteFile( sDir + "/grey.jpg", grey.data(), grey.size() ) );
	CHECK( WriteDocx( sDir + "/report.docx" ) );
	CHECK( WriteOdt( sDir + "/notes.odt" ) );
	CHECK( WriteArchive( sDir + "/bundle.zip", "zip", { { "one.txt", "1" }, { "Two/two.txt", "22" } } ) );
	CHECK( WriteFile( sDir + "/broken.zip", std::string( 2000, 'q' ) ) );
	CHECK( WriteFile( sDir + "/readme.txt", std::string( "just text\n" ) ) );
	if ( bAV )
	{
		CHECK( WriteMp3( sDir, "song.mp3", true ) );
		CHECK( WriteAvi( sDir + "/clip.avi" ) );
	}
	else
		printf( "  skipped audio and video: no ffmpeg program\n" );

	CHECK( LibraryFolders.AddFolder( Engine( sDir ), TRUE ) != NULL );

	// Wait for the builder: every file hashed, its metadata in
	const int nExpected = bAV ? 9 : 7;
	auto lookup = [&]( const char* pszName ) -> CLibraryFile*
	{
		return LibraryMaps.LookupFileByPath( Engine( sDir + "/" + pszName ) );
	};
	bool bDone = false;
	for ( int nWait = 0; nWait < 1200 && ! bDone; ++nWait )
	{
		Sleep( 100 );
		CQuickLock oLock( Library.m_pSection );
		int nHashed = 0;
		for ( const char* pszName : { "picture.png", "grey.jpg", "report.docx", "notes.odt", "bundle.zip",
				"broken.zip", "readme.txt", "song.mp3", "clip.avi" } )
			if ( CLibraryFile* pFile = lookup( pszName ) )
				nHashed += pFile->IsHashed() ? 1 : 0;
		bDone = nHashed == nExpected && LibraryBuilder.GetRemaining() == 0;
	}
	CHECK( bDone );
	Sleep( 500 );		// the last file's thumbnail follows its hash

	CQuickLock oLock( Library.m_pSection );

	CLibraryFile* pFile = lookup( "picture.png" );
	CHECK( IsSchema( pFile, CSchema::uriImage ) );
	CHECK( Attribute( pFile, _T("width") ) == _T("300") && Attribute( pFile, _T("height") ) == _T("200") );
	CHECK( Attribute( pFile, _T("colors") ) == _T("16.7M") );
	CHECK( pFile && pFile->m_bCachedPreview );
	CImageFile thumb;
	CHECK( CThumbCache::Load( Engine( sDir + "/picture.png" ), &thumb ) && thumb.m_nWidth == 128 && thumb.m_nHeight == 85 );

	pFile = lookup( "grey.jpg" );
	CHECK( IsSchema( pFile, CSchema::uriImage ) && Attribute( pFile, _T("colors") ) == _T("Greyscale") );
	CHECK( Attribute( pFile, _T("width") ) == _T("64") );

	pFile = lookup( "report.docx" );
	CHECK( IsSchema( pFile, CSchema::uriDocument ) );
	CHECK( Attribute( pFile, _T("title") ) == L"Quarterly Résumé" );
	CHECK( Attribute( pFile, _T("author") ) == _T("Ada Lovelace") && Attribute( pFile, _T("subject") ) == _T("Numbers") );
	CHECK( Attribute( pFile, _T("keywords") ) == _T("engines, notes") );
	CHECK( Attribute( pFile, _T("comments") ) == _T("First draft & more") );
	CHECK( Attribute( pFile, _T("revision") ) == _T("7") && Attribute( pFile, _T("pages") ) == _T("12") );
	CHECK( Attribute( pFile, _T("format") ) == _T("Microsoft Word") );

	pFile = lookup( "notes.odt" );
	CHECK( IsSchema( pFile, CSchema::uriDocument ) );
	CHECK( Attribute( pFile, _T("title") ) == _T("Compiler Notes") && Attribute( pFile, _T("author") ) == _T("Grace Hopper") );
	CHECK( Attribute( pFile, _T("keywords") ) == _T("bugs, moths") && Attribute( pFile, _T("pages") ) == _T("5") );
	CHECK( Attribute( pFile, _T("revision") ) == _T("3") && Attribute( pFile, _T("format") ) == _T("OpenDocument Text") );

	pFile = lookup( "bundle.zip" );
	CHECK( IsSchema( pFile, CSchema::uriArchive ) );
	CHECK( Attribute( pFile, _T("files") ) == _T("one.txt, two.txt") && Attribute( pFile, _T("folders") ) == _T("Two") );
	CHECK( Attribute( pFile, _T("unpackedsize") ) == _T("3") );

	// Not an archive, nor text with metadata: hashed, nothing more
	pFile = lookup( "broken.zip" );
	CHECK( pFile && pFile->IsHashed() && ! pFile->m_pMetadata && ! pFile->m_bBogus );
	pFile = lookup( "readme.txt" );
	CHECK( pFile && pFile->IsHashed() && ! pFile->m_pMetadata && ! pFile->m_bCachedPreview );

	if ( bAV )
	{
		// The built-in ID3 reader and FFmpeg agree; the cover is the thumbnail
		pFile = lookup( "song.mp3" );
		CHECK( IsSchema( pFile, CSchema::uriAudio ) );
		CHECK( Attribute( pFile, _T("title") ) == L"Tëst Song" && Attribute( pFile, _T("artist") ) == _T("Artist") );
		CHECK( Attribute( pFile, _T("album") ) == _T("Album") && Attribute( pFile, _T("year") ) == _T("2003") );
		CHECK( Attribute( pFile, _T("seconds") ) == _T("3") && Attribute( pFile, _T("sampleRate") ) == _T("44100") );
		CHECK( Attribute( pFile, _T("bitrate") ).Left( 3 ) == _T("128") );
		CHECK( pFile && pFile->m_bCachedPreview );
		CHECK( CThumbCache::Load( Engine( sDir + "/song.mp3" ), &thumb ) && thumb.m_nWidth == 128 && thumb.m_nHeight == 96 );

		pFile = lookup( "clip.avi" );
		CHECK( IsSchema( pFile, CSchema::uriVideo ) );
		CHECK( Attribute( pFile, _T("width") ) == _T("160") && Attribute( pFile, _T("height") ) == _T("120") );
		CHECK( Attribute( pFile, _T("codec") ) == _T("XVID") );
		CHECK( pFile && pFile->m_bCachedPreview );
		CHECK( CThumbCache::Load( Engine( sDir + "/clip.avi" ), &thumb ) && thumb.m_nWidth == 128 && thumb.m_nHeight == 96 );
	}
}

int main()
{
	char szDir[] = "/tmp/shareaza-metadata-XXXXXX";
	if ( ! mkdtemp( szDir ) ) return 2;
	setenv( "HOME", szDir, 1 );
	unsetenv( "XDG_CONFIG_HOME" ); unsetenv( "XDG_DATA_HOME" ); unsetenv( "XDG_DOWNLOAD_DIR" ); unsetenv( "SHAREAZA_CONFIG" );
	theApp.m_fnLog = []( WORD, const CString& str ) { if ( getenv( "TEST_LOG" ) ) printf( "  log: %s\n", (LPCSTR)CT2A( str ) ); };
	Settings.Load();		// SHAREAZA_DATA_DIR: the build folder, where Schemas are staged
	if ( getenv( "TEST_LOG" ) ) Settings.General.LogLevel = MSG_DEBUG;
	CThumbCache::InitDatabase();
	CHECK( SchemaCache.Load() >= 46 );

	TestImageFile( szDir );

	Library.Load();
	theApp.m_bLive = true;		// the library thread waits for this (CShareazaApp::Start)
	TestLibrary( szDir );
	theApp.m_bLive = false;
	LibraryBuilder.CloseThread();
	Library.CloseThread();
	Library.Clear();
	SchemaCache.Clear();

	const std::string sCommand = std::string( "rm -rf " ) + szDir;
	if ( system( sCommand.c_str() ) != 0 ) printf( "could not remove %s\n", szDir );
	printf( "metadata: %d passed, %d failed\n", g_nPassed, g_nFailed );
	return g_nFailed ? 1 : 0;
}
