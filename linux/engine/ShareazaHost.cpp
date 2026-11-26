//
// ShareazaHost.cpp (Linux engine host): the headless CShareazaApp.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "SQLite.h"
#include "Registry.h"
#include "Settings.h"

#include <sys/xattr.h>

#include <sys/random.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <ctime>

namespace { CString BinaryPath(); }

CShareazaApp theApp;

SYSTEM_INFO System = [] { SYSTEM_INFO o; GetSystemInfo( &o ); return o; }();

CShareazaApp::CShareazaApp()
	: m_bBusy( 0 )
	, m_bInteractive( false )
	, m_bLive( false )
	, m_bClosing( false )
	, m_bLimitedConnections( false )
	, m_bIsServer( false )
	, m_bIsWin2000( false )
	, m_bIsVistaOrNewer( true )
	, m_bIs7OrNewer( true )
	, m_nLastInput( 0 )
	, m_pPacketWnd( NULL )
{
	m_strBinaryPath = BinaryPath();
	// Version of the upstream release this port tracks (Prev-I 2.7.11.3).
	m_nVersion[ 0 ] = 2; m_nVersion[ 1 ] = 7; m_nVersion[ 2 ] = 11; m_nVersion[ 3 ] = 3;
	m_sVersion.Format( L"%u.%u.%u.%u", m_nVersion[ 0 ], m_nVersion[ 1 ], m_nVersion[ 2 ], m_nVersion[ 3 ] );
	m_sVersionLong = m_sVersion + L" Linux 64-bit";
	m_sSmartAgent = L"Shareaza " + m_sVersion;
	m_sBuildDate = CString( __DATE__ );
	m_pBTVersion[ 0 ] = 'S'; m_pBTVersion[ 1 ] = 'Z';
	m_pBTVersion[ 2 ] = (BYTE)m_nVersion[ 0 ]; m_pBTVersion[ 3 ] = (BYTE)m_nVersion[ 1 ];
	m_fnLog = []( WORD nType, const CString& strLog )
	{
		static const char* const szLevel[] = { "error", "warning", "notice", "info", "debug" };
		const WORD nLevel = nType & MSG_SEVERITY_MASK;
		fprintf( stderr, "[%s] %s\n", nLevel < 5 ? szLevel[ nLevel ] : "?", (LPCSTR)CStringA( CW2A( strLog, CP_UTF8 ) ) );
	};
}

CShareazaApp::~CShareazaApp()
{
}

bool CShareazaApp::IsLogDisabled(WORD nType) const
{
	return
		// Severity filter
		( static_cast< DWORD >( nType & MSG_SEVERITY_MASK ) > Settings.General.LogLevel ) ||
		// Facility filter
		( ( nType & MSG_FACILITY_MASK ) == MSG_FACILITY_SEARCH && ! Settings.General.SearchLog );
}

void CShareazaApp::Message(WORD nType, UINT nID, ...)
{
	if ( IsLogDisabled( nType ) )
		return;
	CString strFormat;
	CString strTemp;
	if ( LoadString( strFormat, nID ) && ! strFormat.IsEmpty() )
	{
		va_list pArgs;
		va_start( pArgs, nID );
		strTemp.FormatV( strFormat, pArgs );
		va_end( pArgs );
	}
	else
		// The Linux build has no string table yet: say which message it was
		strTemp.Format( _T("[message %u]"), nID );
	PrintMessage( nType, strTemp );
}

void CShareazaApp::Message(WORD nType, LPCTSTR pszFormat, ...)
{
	if ( IsLogDisabled( nType ) )
		return;
	CString strTemp;
	va_list pArgs;
	va_start( pArgs, pszFormat );
	strTemp.FormatV( pszFormat, pArgs );
	va_end( pArgs );
	PrintMessage( nType, strTemp );
}

void CShareazaApp::PrintMessage(WORD nType, const CString& strLog)
{
	if ( m_fnLog )
		m_fnLog( nType, strLog );
}

// GeoIP lookups: not wired up yet in the Linux build.
CString CShareazaApp::GetCountryCode(IN_ADDR) const { return CString(); }
CString CShareazaApp::GetCountryName(IN_ADDR) const { return CString(); }
CString CShareazaApp::GetCountryCode(IN6_ADDR) const { return CString(); }
CString CShareazaApp::GetCountryName(IN6_ADDR) const { return CString(); }

namespace {
	CString EnvPath(const char* szVar, const char* szFallback)
	{
		const char* p = getenv( szVar );
		CStringA s;
		if ( p && *p )
			s = p;
		else
		{
			const char* h = getenv( "HOME" );
			s = CStringA( h ? h : "" ) + "/" + szFallback;
		}
		return compat::ToEnginePath( s );
	}

	CString BinaryPath()
	{
		char sz[ 4096 ];
		const ssize_t n = readlink( "/proc/self/exe", sz, sizeof( sz ) - 1 );
		sz[ n > 0 ? n : 0 ] = 0;
		return compat::ToEnginePath( sz );
	}
}

CString CShareazaApp::GetDocumentsFolder() const { return EnvPath( "XDG_DOCUMENTS_DIR", "Documents" ); }
CString CShareazaApp::GetDownloadsFolder() const { return EnvPath( "XDG_DOWNLOAD_DIR", "Downloads" ); }
CString CShareazaApp::GetAppDataFolder() const { return EnvPath( "XDG_CONFIG_HOME", ".config" ); }
CString CShareazaApp::GetLocalAppDataFolder() const { return EnvPath( "XDG_DATA_HOME", ".local/share" ); }
// Data\Shareaza.db3 in the user folder (the thumbnail cache), as on Windows
CDatabase* CShareazaApp::GetDatabase() const
{
	return new CDatabase( Settings.General.UserPath + _T("\\Data\\") CLIENT_NAME_T _T(".db3") );
}

CString CShareazaApp::GetProgramFilesFolder() const
{
	if ( const char* p = getenv( "SHAREAZA_DATA_DIR" ) )
		return compat::ToEnginePath( p );
	return m_strBinaryPath.Left( m_strBinaryPath.ReverseFind( L'\\' ) );
}

BOOL CreateDirectory(LPCTSTR szPath)
{
	// Like Shareaza.cpp's: create every missing folder along the path.
	CString strPath( szPath );
	strPath.TrimRight( L'\\' );
	if ( strPath.IsEmpty() ) return FALSE;
	if ( PathIsDirectory( strPath ) ) return TRUE;
	for ( int nPos = strPath.Find( L'\\', 1 ); nPos != -1; nPos = strPath.Find( L'\\', nPos + 1 ) )
		CreateDirectoryW( strPath.Left( nPos ), NULL );
	return CreateDirectoryW( strPath, NULL ) || PathIsDirectory( strPath );
}

// ---------------------------------------------------------------------------

BOOL LoadString(CString& str, UINT nID)
{
	return str.LoadString( nID );
}

CString LoadString(UINT nID)
{
	CString str;
	str.LoadString( nID );
	return str;
}

BOOL LoadSourcesString(CString& str, DWORD num, bool bFraction)
{
	UINT nID;
	if ( bFraction )
		nID = IDS_STATUS_SOURCESOF;
	else if ( num == 0 )
		nID = IDS_STATUS_NOSOURCES;
	else if ( num == 1 )
		nID = IDS_STATUS_SOURCE;
	else if ( ( num % 100 ) > 10 && ( num % 100 ) < 20 )
		nID = IDS_STATUS_SOURCES11TO19;
	else
	{
		switch ( num % 10 )
		{
		case 0:		nID = IDS_STATUS_SOURCESTENS; break;
		case 1:		nID = IDS_STATUS_SOURCES; break;
		case 2:
		case 3:
		case 4:		nID = IDS_STATUS_SOURCES2TO4; break;
		default:	nID = IDS_STATUS_SOURCES5TO9; break;
		}
	}
	return LoadString( str, nID );
}

// ---------------------------------------------------------------------------
// "2002-04-30T08:30Z" times, as Shareaza.cpp writes and reads them (UTC,
// minutes). Windows converts with mktime twice; timegm gives the same value
// without the daylight-saving hour that can slip in that way.

DWORD TimeFromString(LPCTSTR pszTime)
{
	SYSTEMTIME st = {};
	FILETIME ft;
	if ( ! TimeFromString( pszTime, &ft ) || ! FileTimeToSystemTime( &ft, &st ) )
		return 0;
	tm t = {};
	t.tm_year = st.wYear - 1900;
	t.tm_mon = st.wMonth - 1;
	t.tm_mday = st.wDay;
	t.tm_hour = st.wHour;
	t.tm_min = st.wMinute;
	const time_t tVal = timegm( &t );
	return tVal == (time_t)-1 ? 0 : (DWORD)tVal;
}

CString TimeToString(time_t tVal)
{
	tm t = {};
	CString str;
	if ( gmtime_r( &tVal, &t ) )
		str.Format( _T("%.4i-%.2i-%.2iT%.2i:%.2iZ"), t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min );
	return str;
}

BOOL TimeFromString(LPCTSTR pszTime, FILETIME* pTime)
{
	if ( _tcslen( pszTime ) != 17 ) return FALSE;
	if ( pszTime[4] != '-' || pszTime[7] != '-' ) return FALSE;
	if ( pszTime[10] != 'T' || pszTime[13] != ':' || pszTime[16] != 'Z' ) return FALSE;

	SYSTEMTIME pOut = {};
	int nPart[ 5 ];
	static const int nAt[ 5 ] = { 0, 5, 8, 11, 14 };
	for ( int i = 0; i < 5; ++i )
	{
		LPCTSTR psz = pszTime + nAt[ i ];
		if ( i )
			while ( *psz == '0' ) ++psz;		// "08" is not octal
		if ( _stscanf( psz, _T("%i"), &nPart[ i ] ) != 1 )
		{
			// "00": Shareaza.cpp rejects the time here; it is a valid zero
			if ( i == 0 || psz == pszTime + nAt[ i ] )
				return FALSE;
			nPart[ i ] = 0;
		}
	}
	pOut.wYear = WORD( nPart[ 0 ] );
	pOut.wMonth = WORD( nPart[ 1 ] );
	pOut.wDay = WORD( nPart[ 2 ] );
	pOut.wHour = WORD( nPart[ 3 ] );
	pOut.wMinute = WORD( nPart[ 4 ] );
	return SystemTimeToFileTime( &pOut, pTime );
}

CString TimeToString(FILETIME* pTime)
{
	SYSTEMTIME pOut = {};
	CString str;
	FileTimeToSystemTime( pTime, &pOut );
	str.Format( _T("%.4u-%.2u-%.2uT%.2u:%.2uZ"), pOut.wYear, pOut.wMonth, pOut.wDay, pOut.wHour, pOut.wMinute );
	return str;
}

CString GetErrorString(DWORD dwError)
{
	return CString( CA2W( strerror( (int)dwError ), CP_UTF8 ) );
}


namespace compat {
	void RandomBytes(void* p, size_t n)
	{
		BYTE* b = static_cast< BYTE* >( p );
		while ( n )
		{
			const ssize_t r = getrandom( b, n, 0 );
			if ( r < 0 )
			{
				if ( errno == EINTR ) continue;
				abort();	// no entropy source: refuse to run with predictable numbers
			}
			b += r;
			n -= (size_t)r;
		}
	}
}

template <> __int8 GetRandomNum<__int8>(const __int8& min, const __int8& max)
{
	return (__int8)GetRandomNum< unsigned __int8 >( (unsigned __int8)( min - SCHAR_MIN ), (unsigned __int8)( max - SCHAR_MIN ) ) + SCHAR_MIN;
}
template <> __int16 GetRandomNum<__int16>(const __int16& min, const __int16& max)
{
	return (__int16)( GetRandomNum< unsigned __int16 >( (unsigned __int16)( min - SHRT_MIN ), (unsigned __int16)( max - SHRT_MIN ) ) + SHRT_MIN );
}
template <> __int32 GetRandomNum<__int32>(const __int32& min, const __int32& max)
{
	return (__int32)( (__int64)GetRandomNum< unsigned __int32 >( (unsigned __int32)( (__int64)min - INT_MIN ), (unsigned __int32)( (__int64)max - INT_MIN ) ) + INT_MIN );
}
template <> __int64 GetRandomNum<__int64>(const __int64& min, const __int64& max)
{
	return (__int64)( GetRandomNum< unsigned __int64 >( (unsigned __int64)min - (unsigned __int64)LLONG_MIN, (unsigned __int64)max - (unsigned __int64)LLONG_MIN ) + (unsigned __int64)LLONG_MIN );
}

// ---------------------------------------------------------------------------
// Profile functions. WriteProfileString with a NULL value deletes the entry,
// as CWinApp does; the store keeps it as an empty string.

CString CShareazaApp::GetProfileString(LPCTSTR pszSection, LPCTSTR pszEntry, LPCTSTR pszDefault)
{
	return CRegistry::GetString( pszSection, pszEntry, pszDefault );
}

BOOL CShareazaApp::WriteProfileString(LPCTSTR pszSection, LPCTSTR pszEntry, LPCTSTR pszValue)
{
	return CRegistry::SetString( pszSection, pszEntry, pszValue ? pszValue : L"" );
}

UINT CShareazaApp::GetProfileInt(LPCTSTR pszSection, LPCTSTR pszEntry, int nDefault)
{
	return (UINT)CRegistry::GetInt( pszSection, pszEntry, nDefault );
}

BOOL CShareazaApp::WriteProfileInt(LPCTSTR pszSection, LPCTSTR pszEntry, int nValue)
{
	return CRegistry::SetInt( pszSection, pszEntry, nValue );
}

// ---------------------------------------------------------------------------
// MsgBox: there is nobody to ask. Log the question and give the answer the
// caller stored as its default (pnDefault, numbered as in StdAfx.h), or the
// safe answer: OK, Cancel, No or Ignore.

INT_PTR MsgBox(LPCTSTR lpszText, UINT nType, UINT, DWORD* pnDefault, DWORD)
{
	theApp.Message( MSG_NOTICE, L"(no interface) %s", lpszText ? lpszText : L"" );
	const DWORD nStored = pnDefault ? *pnDefault : 0;
	switch ( nType & 0x0F )
	{
	case MB_OKCANCEL:          return nStored == 1 ? IDOK : IDCANCEL;
	case MB_ABORTRETRYIGNORE:  return nStored == 1 ? IDABORT : nStored == 2 ? IDRETRY : IDIGNORE;
	case MB_YESNOCANCEL:       return nStored == 2 ? IDYES : nStored == 1 ? IDNO : IDCANCEL;
	case MB_YESNO:             return nStored == 2 ? IDYES : IDNO;
	case MB_RETRYCANCEL:       return nStored == 1 ? IDRETRY : IDCANCEL;
	case MB_CANCELTRYCONTINUE: return nStored == 2 ? IDTRYAGAIN : nStored == 3 ? IDCONTINUE : IDCANCEL;
	default:                   return IDOK;
	}
}

INT_PTR MsgBox(UINT nIDPrompt, UINT nType, UINT nIDHelp, DWORD* pnDefault, DWORD nTimer)
{
	return MsgBox( (LPCTSTR)LoadString( nIDPrompt ), nType, nIDHelp, pnDefault, nTimer );
}

// ---------------------------------------------------------------------------
// CApplication (Application.h): the object Windows hands to COM plugins.
// Linux has no plugins; objects that offer it to scripts report it missing.

#include "Application.h"

HRESULT CApplication::GetApp(IApplication** pp) throw() { if ( pp ) *pp = NULL; return E_NOTIMPL; }
HRESULT CApplication::GetUI(IUserInterface** pp) throw() { if ( pp ) *pp = NULL; return E_NOTIMPL; }
HRESULT CApplication::GetSettings(ISettings** pp) throw() { if ( pp ) *pp = NULL; return E_NOTIMPL; }

// ---------------------------------------------------------------------------
// Folder GUIDs in extended attributes

namespace { const char* const GUID_XATTR = "user.shareaza.guid"; }

bool LoadGUID(const CString& sFilename, Hashes::Guid& oGUID)
{
	if ( ! Settings.Library.UseFolderGUID )
		return false;
	Hashes::Guid oTmpGUID;
	const ssize_t n = getxattr( compat::ToNativePath( sFilename ).c_str(), GUID_XATTR, &*oTmpGUID.begin(), oTmpGUID.byteCount );
	if ( n != (ssize_t)oTmpGUID.byteCount )
		return false;
	oTmpGUID.validate();
	oGUID = oTmpGUID;
	return true;
}

bool SaveGUID(const CString& sFilename, const Hashes::Guid& oGUID)
{
	if ( ! Settings.Library.UseFolderGUID )
		return false;
	Hashes::Guid oCurrentGUID;
	if ( LoadGUID( sFilename, oCurrentGUID ) && oCurrentGUID == oGUID )
		return true;
	return setxattr( compat::ToNativePath( sFilename ).c_str(), GUID_XATTR, &*oGUID.begin(), oGUID.byteCount, 0 ) == 0;
}

CString SafeFilename(CString strName, bool bPath)
{
	strName.Replace( _T("%20"), _T(" ") );	// restore spaces
	for ( ;; )
	{
		const int nChar = strName.FindOneOf( bPath ? _T("/:*?\"<>|") : _T("\\/:*?\"<>|") );
		if ( nChar == -1 ) break;
		strName.SetAt( nChar, _T('_') );
	}
	return strName;
}

// ---------------------------------------------------------------------------
// Embedded resources: none in the Linux build yet.

bool ResourceRequest(const CString&, CBuffer&, CString&) { return false; }
CString LoadHTML(HINSTANCE, UINT) { return CString(); }
CString LoadRichHTML(UINT, CString&, CShareazaFile*) { return CString(); }
