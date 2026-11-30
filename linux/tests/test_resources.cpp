// The resources generated from Shareaza.rc (linux/engine/ResourcesLinux.cpp):
// the string table, LoadHTML and LoadRichHTML, and the web remote serving
// its pages, style sheet, images and icon to a real HTTP request over a
// socket pair. Nothing goes on the network.

#include "StdAfx.h"
#include "Shareaza.h"
#include "Buffer.h"
#include "Connection.h"
#include "Remote.h"
#include "Settings.h"
#include "ShareazaFile.h"
#include "Library.h"
#include "LibraryFolders.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

static int g_nFailed = 0, g_nPassed = 0;
#define CHECK(x) do { if ( x ) ++g_nPassed; else { ++g_nFailed; printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x ); } } while ( 0 )

static std::string ReadFile(const std::string& sPath)
{
	std::ifstream f( sPath, std::ios::binary );
	std::stringstream s;
	s << f.rdbuf();
	return s.str();
}

static std::string Res(const char* pszName)
{
	return ReadFile( std::string( SHAREAZA_SRC "/shareaza/Res/" ) + pszName );
}

// A text resource as a Windows checkout holds it: CRLF line ends
static std::string Crlf(std::string s)
{
	std::string out;
	for ( char c : s )
	{
		if ( c == '\n' && ( out.empty() || out.back() != '\r' ) )
			out += '\r';
		out += c;
	}
	return out;
}

static CString Widen(const std::string& s)
{
	return CString( CStringA( s.c_str(), (int)s.size() ) );
}

static void TestStrings()
{
	CString str;
	CHECK( LoadString( str, IDR_MAINFRAME ) && str == _T("Shareaza") );
	CHECK( LoadString( IDS_STATUS_UNKNOWN ) == _T("Unknown") );
	// "" is a quote, \n a line break
	CHECK( LoadString( IDS_SECURITY_BANNED_USERAGENT ) == _T("Client %s has a prohibited user agent \"%s\", banning.") );
	CHECK( LoadString( IDS_TEMPLATE_DELETE ) == _T("Are you sure you want to delete the \"%s\" template?\nThis cannot be undone.") );
	CHECK( LoadString( IDS_COMMANDLINE ).Find( _T("Command-line options:\n\n-tray") ) == 0 );
	// CString::LoadString and the MFC-style forms read the same table
	CString strDirect;
	CHECK( strDirect.LoadString( IDS_STATUS_UNKNOWN ) && strDirect == _T("Unknown") );
	CStringA strNarrow;
	CHECK( strNarrow.LoadString( IDS_STATUS_UNKNOWN ) && strNarrow == "Unknown" );
	CString strFormatted;
	strFormatted.Format( LoadString( IDS_TLS_HANDSHAKE_FAILED ), _T("example.com"), _T("no reason") );
	CHECK( strFormatted == _T("TLS handshake with example.com failed: no reason.") );

	// What the table does not have
	CHECK( ! LoadString( str, 65000 ) && str.IsEmpty() );
	CHECK( ! LoadString( str, 5 ) && str.IsEmpty() );		// popup menus, as CSkin::LoadString
	// A string set at run time overrides the table, as a skin's does on Windows
	compat::SetResourceString( IDS_STATUS_UNKNOWN, L"Unbekannt" );
	CHECK( LoadString( IDS_STATUS_UNKNOWN ) == _T("Unbekannt") );

	// Log messages by string ID are formatted with the table's text
	CString sLogged;
	theApp.m_fnLog = [&sLogged]( WORD, const CString& s ) { sLogged = s; };
	theApp.Message( MSG_ERROR, IDS_TLS_HANDSHAKE_FAILED, _T("host.test"), _T("expired") );
	CHECK( sLogged == _T("TLS handshake with host.test failed: expired.") );
	theApp.Message( MSG_ERROR, 65000 );
	CHECK( sLogged == _T("[message 65000]") );
	theApp.m_fnLog = []( WORD, const CString& ) {};
}

static void TestHtml()
{
	// HTML, XSL and GZIP resources come back as the source files
	CHECK( LoadHTML( NULL, IDR_HTML_BUSY ) == Widen( Crlf( Res( "Busy.htm" ) ) ) );
	CHECK( LoadHTML( NULL, IDR_HTML_ABOUT ) == Widen( Crlf( Res( "About.htm" ) ) ) );		// GZIP
	CHECK( LoadHTML( NULL, IDR_HTML_BROWSER ) == Widen( Crlf( Res( "Browser.htm" ) ) ) );	// GZIP
	CHECK( LoadHTML( NULL, IDR_HTML_STYLE ) == Widen( Crlf( Res( "style.css" ) ) ) );		// GZIP
	CHECK( LoadHTML( NULL, IDR_XSL_ShareazaFileListStyle ) == Widen( Crlf( Res( "ShareazaFileListStyle.xsl" ) ) ) );
	CHECK( LoadHTML( NULL, IDR_XML_SCHEMA_MAPS ) == Widen( Crlf( Res( "SchemaMappings.xml" ) ) ) );
	CHECK( ! LoadHTML( NULL, IDR_HTML_ABOUT ).IsEmpty() );
	CHECK( LoadHTML( NULL, 65000 ).IsEmpty() );
	CHECK( LoadHTML( NULL, IDR_HOME_HEADER_1 ).IsEmpty() );		// a PNG is not text

	// The first line is the status, and <% %> fields are filled in
	CString strResponse;
	CString strBody = LoadRichHTML( IDR_HTML_FILENOTFOUND, strResponse, NULL );
	CHECK( strResponse == _T("404 File Not Found\r\n") );
	CHECK( strBody.Find( _T("<!DOCTYPE html") ) == 0 );
	theApp.m_sSmartAgent = _T("Shareaza 9.9.9.9");
	strBody = LoadRichHTML( IDR_HTML_ABOUT, strResponse, NULL );
	CHECK( strResponse.Find( _T("200 OK") ) == 0 );
	CHECK( strBody.Find( _T("<%") ) < 0 );
	CHECK( strBody.Find( _T("Shareaza 9.9.9.9") ) >= 0 );
	CHECK( strBody.Find( MOD_CLIENT_NAME_T ) >= 0 );
}

static void TestResourceRequest()
{
	CBuffer oBuffer;
	CString sHeader;
	CHECK( ResourceRequest( _T("/style.css"), oBuffer, sHeader ) );
	CHECK( sHeader == _T("Content-Type: text/css\r\n") );
	CHECK( std::string( (const char*)oBuffer.m_pBuffer, oBuffer.m_nLength ) == Crlf( Res( "style.css" ) ) );

	const struct { LPCTSTR szPath; const char* pszFile; LPCTSTR szType; } oFiles[] =
	{
		{ _T("/header_1.png"), "HomeHeader.1.png", _T("image/png") },
		{ _T("/header_2.png"), "HomeHeader.2.png", _T("image/png") },
		{ _T("/favicon.ico"), "Shareaza.ico", _T("image/x-icon") },
	};
	for ( const auto& o : oFiles )
	{
		CBuffer oFile;
		CString sType;
		CHECK( ResourceRequest( o.szPath, oFile, sType ) );
		CHECK( sType == CString( _T("Content-Type: ") ) + o.szType + _T("\r\n") );
		CHECK( std::string( (const char*)oFile.m_pBuffer, oFile.m_nLength ) == Res( o.pszFile ) );
	}
	CBuffer oNone;
	CHECK( ! ResourceRequest( _T("/nothing.png"), oNone, sHeader ) );
	CHECK( oNone.m_nLength == 0 );
}

// A connection as CHandshake accepts it, before it hands it to CRemote
class CTestConnection : public CConnection
{
public:
	CTestConnection() : CConnection( PROTOCOL_HTTP ) {}
	virtual ~CTestConnection() {}
};

// One HTTP request to the web remote over a socket pair: the response, whole
static std::string RemoteRequest(const char* pszRequest, DWORD nAddress = INADDR_LOOPBACK)
{
	int fd[ 2 ];
	if ( socketpair( AF_UNIX, SOCK_STREAM, 0, fd ) != 0 )
		return std::string();
	send( fd[ 1 ], pszRequest, strlen( pszRequest ), 0 );

	SOCKADDR_IN oHost = {};
	oHost.sin_family = AF_INET;
	oHost.sin_addr.s_addr = htonl( nAddress );
	CTestConnection* pConnection = new CTestConnection();
	pConnection->AcceptFrom( fd[ 0 ], &oHost );
	CRemote* pRemote = new CRemote( pConnection );		// reads the request and answers it
	delete pConnection;
	delete pRemote;										// closes its end

	std::string sResponse;
	char p[ 65536 ];
	for ( ssize_t n; ( n = recv( fd[ 1 ], p, sizeof( p ), 0 ) ) > 0; )
		sResponse.append( p, n );
	close( fd[ 1 ] );
	return sResponse;
}

static std::string Body(const std::string& sResponse)
{
	const size_t n = sResponse.find( "\r\n\r\n" );
	return n == std::string::npos ? std::string() : sResponse.substr( n + 4 );
}

static void TestRemote()
{
	Settings.Remote.Enable = true;

	// The about page (a GZIP resource) at /
	std::string s = RemoteRequest( "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n" );
	CHECK( s.find( "HTTP/1.1 200 OK\r\n" ) == 0 );
	CHECK( s.find( "<%" ) == std::string::npos );
	CHECK( Body( s ).find( "<!DOCTYPE html" ) == 0 );

	// The login page, from the Remote folder staged beside the program
	s = RemoteRequest( "GET /remote/ HTTP/1.1\r\nHost: localhost\r\n\r\n" );
	CHECK( s.find( "HTTP/1.1 200 OK\r\n" ) == 0 );
	CHECK( s.find( "Content-Type: text/html; charset=UTF-8\r\n" ) != std::string::npos );
	CHECK( s.find( "href=\"images/shareaza.css\"" ) != std::string::npos );		// commonHeader.htm
	CHECK( s.find( "<form" ) != std::string::npos || s.find( "<FORM" ) != std::string::npos );	// login.htm
	CHECK( s.find( "<%" ) == std::string::npos );

	// The style sheet it links to, from Remote/images, needs a session
	s = RemoteRequest( "GET /remote/images/shareaza.css HTTP/1.1\r\n\r\n" );
	CHECK( s.find( "HTTP/1.1 302 Found\r\n" ) == 0 );
	CHECK( s.find( "Location: /remote/\r\n" ) != std::string::npos );

	// Logging in. Remote.Password is the SHA-1 of the UTF-16 password, as the
	// Windows settings page stores it.
	CSHA oSHA;
	const std::u16string sPassword( u"s3cret ünï" );
	oSHA.Add( sPassword.data(), sPassword.size() * sizeof( char16_t ) );
	oSHA.Finish();
	Hashes::Sha1Hash oHash;
	oSHA.GetHash( &oHash[ 0 ] );
	oHash.validate();
	Settings.Remote.Username = _T("admin");
	Settings.Remote.Password = oHash.toString();

	s = RemoteRequest( "GET /remote/?username=admin&password=wrong&submit=1 HTTP/1.1\r\n\r\n" );
	CHECK( s.find( "HTTP/1.1 200 OK\r\n" ) == 0 );		// the login page again
	CHECK( s.find( "Set-Cookie" ) == std::string::npos );
	s = RemoteRequest( "GET /remote/?username=admin&password=s3cret%20%C3%BCn%C3%AF HTTP/1.1\r\n\r\n" );
	CHECK( s.find( "HTTP/1.1 302 Found\r\n" ) == 0 );
	CHECK( s.find( "Location: /remote/home?" ) != std::string::npos );
	const size_t nCookie = s.find( "Set-Cookie: ShareazaRemote=" );
	CHECK( nCookie != std::string::npos );
	const std::string sCookie = nCookie == std::string::npos ? std::string() :
		s.substr( nCookie + 12, s.find( ';', nCookie ) - nCookie - 12 );

	const std::string sImage = "GET /remote/images/shareaza.css HTTP/1.1\r\nCookie: " + sCookie + "\r\n\r\n";
	s = RemoteRequest( sImage.c_str() );
	CHECK( s.find( "HTTP/1.1 200 OK\r\n" ) == 0 );
	CHECK( Body( s ) == ReadFile( SHAREAZA_SRC "/Remote/Common/images/shareaza.css" ) );
	const std::string sHome = "GET /remote/home HTTP/1.1\r\nCookie: " + sCookie + "\r\n\r\n";
	s = RemoteRequest( sHome.c_str() );
	CHECK( s.find( "HTTP/1.1 200 OK\r\n" ) == 0 );
	CHECK( s.find( "<%" ) == std::string::npos );
	const std::string sLogout = "GET /remote/logout HTTP/1.1\r\nCookie: " + sCookie + "\r\n\r\n";
	s = RemoteRequest( sLogout.c_str() );
	CHECK( s.find( "Location: /remote/\r\n" ) != std::string::npos );
	s = RemoteRequest( sImage.c_str() );
	CHECK( s.find( "HTTP/1.1 302 Found\r\n" ) == 0 );		// the session is gone

	// The upload server's pages' images and style sheet, from the resources
	s = RemoteRequest( "GET /header_1.png HTTP/1.1\r\n\r\n" );
	CHECK( s.find( "Content-Type: image/png\r\n" ) != std::string::npos );
	CHECK( Body( s ) == Res( "HomeHeader.1.png" ) );
	s = RemoteRequest( "GET /style.css HTTP/1.1\r\n\r\n" );
	CHECK( Body( s ) == Crlf( Res( "style.css" ) ) );
	s = RemoteRequest( "GET /favicon.ico HTTP/1.1\r\n\r\n" );
	CHECK( Body( s ) == Res( "Shareaza.ico" ) );

	// Anything else is the "please share" page (a GZIP resource)
	s = RemoteRequest( "GET /nothing-here HTTP/1.1\r\n\r\n" );
	CHECK( s.find( "HTTP/1.1 403 Please Share\r\n" ) == 0 );
	CHECK( Body( s ).find( "<!DOCTYPE html" ) == 0 );
	CHECK( s.find( "<%" ) == std::string::npos );
}

// Logs in to the remote: the session cookie, "ShareazaRemote=<n>"
static std::string Login()
{
	const std::string s = RemoteRequest( "GET /remote/?username=admin&password=s3cret%20%C3%BCn%C3%AF HTTP/1.1\r\n\r\n" );
	const size_t n = s.find( "Set-Cookie: " );
	return n == std::string::npos ? std::string() : s.substr( n + 12, s.find( ';', n ) - n - 12 );
}

static std::string Api(const std::string& sCookie, const std::string& sQuery)
{
	const std::string sRequest = "GET /remote/api/v1/" + sQuery + " HTTP/1.1\r\nCookie: " + sCookie + "\r\n\r\n";
	return RemoteRequest( sRequest.c_str() );
}

static bool Has(const std::string& s, const std::string& sPart)
{
	return s.find( sPart ) != std::string::npos;
}

// The JSON API (/remote/api/v1/), as Shareaza-Qt uses it. On Linux every path
// in a request or a reply is native.
static void TestApi(const std::string& sHome)
{
	const std::string sCookie = Login();
	CHECK( ! sCookie.empty() );

	std::string s = Api( sCookie, "status" );
	CHECK( s.find( "HTTP/1.1 200 OK\r\n" ) == 0 );
	CHECK( Has( s, "Content-Type: application/json; charset=UTF-8\r\n" ) );
	CHECK( Has( s, "Cache-Control: no-store\r\n" ) );
	CHECK( Has( s, "\"ok\":true,\"api\":1" ) );
	CHECK( Has( s, "\"platform\":\"linux\"" ) );
	CHECK( Has( s, "\"localOnly\":true" ) );
	CHECK( Has( s, "\"downloadsPath\":\"" + sHome + "/Downloads/Shareaza\"" ) );
	CHECK( ! Has( s, "commonFooter" ) && ! Has( s, "</html>" ) );		// no page footer on JSON
	CHECK( Has( Api( "ShareazaRemote=1", "status" ), "HTTP/1.1 302 Found" ) );	// needs a session
	CHECK( Has( Api( sCookie, "nothing" ), "\"ok\":false,\"error\":\"unknown endpoint\"" ) );

	// Library folders, by native path
	const std::string sMusic = sHome + "/My Music";
	const std::string sMusicQ = sHome + "/My%20Music";
	mkdir( sMusic.c_str(), 0700 );
	s = Api( sCookie, "library/folders?add=" + sMusicQ + "&shared=0" );
	CHECK( Has( s, "\"ok\":true" ) );
	CHECK( Has( s, "{\"path\":\"" + sMusic + "\",\"name\":\"My Music\",\"shared\":false" ) );
	{
		CQuickLock oLock( Library.m_pSection );
		CHECK( LibraryFolders.GetFolder( compat::ToEnginePath( sMusic.c_str() ) ) != NULL );
	}
	CHECK( Has( Api( sCookie, "library/folders?add=" + sMusicQ ), "already in the library" ) );
	CHECK( Has( Api( sCookie, "library/folders?add=" + sHome + "/missing" ), "folder not found" ) );
	CHECK( Has( Api( sCookie, "library/folders?add=" + compat::ToNativePath( Settings.General.Path ) ), "cannot be added" ) );
	s = Api( sCookie, "library/folders?share=" + sMusicQ + "/&value=1" );		// a trailing slash is trimmed
	CHECK( Has( s, "\"name\":\"My Music\",\"shared\":true" ) );
	s = Api( sCookie, "library/files?folder=" + sMusicQ );
	CHECK( Has( s, "{\"ok\":true,\"folder\":\"" + sMusic + "\",\"files\":[" ) );
	CHECK( Has( Api( sCookie, "library/files?folder=" + sHome ), "folder is not in the library" ) );
	CHECK( Has( Api( sCookie, "library/folders?remove=" + sHome ), "not a top-level library folder" ) );
	s = Api( sCookie, "library/folders?remove=" + sMusicQ );
	CHECK( Has( s, "{\"ok\":true,\"folders\":[]}" ) );

	// A client written for Shareaza under Wine (Shareaza-Qt) sends Z:\ paths
	std::string sWine = "Z:" + sMusicQ;
	for ( char& c : sWine ) if ( c == '/' ) c = '\\';
	s = Api( sCookie, "library/folders?add=" + sWine + "&shared=1" );
	CHECK( Has( s, "{\"path\":\"" + sMusic + "\",\"name\":\"My Music\",\"shared\":true" ) );
	CHECK( Has( Api( sCookie, "library/folders?remove=" + sWine ), "{\"ok\":true,\"folders\":[]}" ) );

	// Settings: path settings are native too
	s = Api( sCookie, "settings?section=Downloads" );
	CHECK( Has( s, "\"name\":\"CompletePath\",\"type\":\"string\",\"value\":\"" + sHome + "/Downloads/Shareaza\"" ) );
	CHECK( ! Has( s, "\"section\":\"Connection\"" ) );
	s = Api( sCookie, "settings?section=Downloads&name=TorrentPath&value=" + sHome + "/Torrents" );
	CHECK( Has( s, "\"value\":\"" + sHome + "/Torrents\"" ) );
	CHECK( compat::ToNativePath( Settings.Downloads.TorrentPath ) == sHome + "/Torrents" );
	s = Api( sCookie, "settings?section=Connection&name=InPort&value=7001" );
	CHECK( Has( s, "\"name\":\"InPort\",\"type\":\"number\",\"value\":7001" ) );
	CHECK( Settings.Connection.InPort == 7001 );
	CHECK( Has( Api( sCookie, "settings?section=Connection&name=InPort&value=x" ), "expected a number" ) );
	CHECK( Has( Api( sCookie, "settings?section=Remote&name=Username&value=x" ), "read-only" ) );
	CHECK( Settings.Remote.Username == _T("admin") );
	CHECK( Has( Api( sCookie, "settings?section=Nope&name=Nope&value=1" ), "no such setting" ) );

	CHECK( Has( Api( sCookie, "torrent/open?path=" + sHome + "/none.torrent" ), "not a valid .torrent file" ) );
	CHECK( Has( Api( sCookie, "torrent/open" ), "missing path" ) );

	// Remote.LocalOnly (the default): another computer gets no answer at all
	const DWORD nLan = 0xC0A80105;		// 192.168.1.5
	CHECK( RemoteRequest( "GET /remote/ HTTP/1.1\r\n\r\n", nLan ).empty() );
	Settings.Remote.LocalOnly = false;
	CHECK( RemoteRequest( "GET /remote/ HTTP/1.1\r\n\r\n", nLan ).find( "HTTP/1.1 200 OK" ) == 0 );
	Settings.Remote.LocalOnly = true;
}

int main()
{
	char szDir[] = "/tmp/shareaza-resources-XXXXXX";
	if ( ! mkdtemp( szDir ) ) return 2;
	setenv( "HOME", szDir, 1 );
	unsetenv( "XDG_CONFIG_HOME" ); unsetenv( "XDG_DATA_HOME" ); unsetenv( "XDG_DOWNLOAD_DIR" ); unsetenv( "SHAREAZA_CONFIG" );
	theApp.m_fnLog = []( WORD, const CString& ) {};
	Settings.Load();		// SHAREAZA_DATA_DIR: the build folder, where Remote is staged

	TestStrings();
	TestHtml();
	TestResourceRequest();
	TestRemote();
	TestApi( szDir );

	std::string sCommand = std::string( "rm -rf " ) + szDir;
	if ( system( sCommand.c_str() ) != 0 ) printf( "could not remove %s\n", szDir );
	printf( "resources: %d passed, %d failed\n", g_nPassed, g_nFailed );
	return g_nFailed ? 1 : 0;
}
