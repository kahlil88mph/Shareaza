//
// ResourcesLinux.cpp (Linux engine host): strings, HTML and the web
// remote's files from the resources tools/rc2res.py generates.
//
// On Windows these come from Shareaza.exe's resources through FindResource
// (Shareaza.cpp: LoadString via the skin, LoadHTML, LoadRichHTML,
// ResourceRequest). The Linux versions read the generated tables instead
// and otherwise do what Shareaza.cpp does; LoadRichHTML is its code
// unchanged. The skin's translated strings are not loaded yet: every string
// is the English one from the string table.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "Buffer.h"
#include "Neighbours.h"
#include "Network.h"
#include "ShareazaFile.h"
#include "ResourcesLinux.h"

#include <algorithm>
#include <cstring>

namespace LinuxResources {

const wchar_t* FindString(unsigned int nID)
{
	const StringEntry* pEnd = Strings + StringCount;
	const StringEntry* p = std::lower_bound( Strings, pEnd, nID,
		[]( const StringEntry& e, unsigned int n ) { return e.nID < n; } );
	return ( p != pEnd && p->nID == nID ) ? p->pszText : NULL;
}

const BlobEntry* FindBlob(unsigned int nID, const char* pszType)
{
	for ( size_t i = 0; i < BlobCount; ++i )
		if ( Blobs[ i ].nID == nID && strcmp( Blobs[ i ].pszType, pszType ) == 0 )
			return &Blobs[ i ];
	return NULL;
}

namespace {
	// CString::LoadString reads the string table from here (compat/cstring.h)
	const struct CRegister
	{
		CRegister() { compat::SetResourceStringSource( &FindString ); }
	} g_oRegister;
}

} // namespace LinuxResources

// As CSkin::LoadString without a skin: IDs below 10 are popup menus, and
// strings set with compat::SetResourceString override the table.
BOOL LoadString(CString& str, UINT nID)
{
	if ( nID < 10 )
	{
		str.Empty();
		return FALSE;
	}
	return str.LoadString( nID );
}

CString LoadString(UINT nID)
{
	CString str;
	LoadString( str, nID );
	return str;
}

CString LoadHTML(HINSTANCE /*hInstance*/, UINT nResourceID)
{
	using namespace LinuxResources;
	CString strBody;
	const BlobEntry* pBlob = FindBlob( nResourceID, "HTML" );
	if ( ! pBlob )
		pBlob = FindBlob( nResourceID, "XSL" );
	CBuffer buf;
	if ( pBlob )
		buf.Add( pBlob->pData, pBlob->nSize );
	else if ( ( pBlob = FindBlob( nResourceID, "GZIP" ) ) != NULL )
	{
		buf.Add( pBlob->pData, pBlob->nSize );
		if ( ! buf.Ungzip() )
			return strBody;
	}
	else
		return strBody;

	// The code page Windows uses: CP_ACP (all of these files are ASCII)
	const int nWide = MultiByteToWideChar( CP_ACP, 0, (LPCSTR)buf.m_pBuffer, (int)buf.m_nLength, NULL, 0 );
	LPTSTR pszOutput = strBody.GetBuffer( nWide + 1 );
	MultiByteToWideChar( CP_ACP, 0, (LPCSTR)buf.m_pBuffer, (int)buf.m_nLength, pszOutput, nWide );
	pszOutput[ nWide ] = _T('\0');
	strBody.ReleaseBuffer();
	return strBody;
}

// Shareaza.cpp's LoadRichHTML, unchanged
CString LoadRichHTML(UINT nResourceID, CString& strResponse, CShareazaFile* pFile)
{
	CString strBody = LoadHTML( GetModuleHandle( NULL ), nResourceID );

	bool bWindowsEOL = true;
	int nBreak = strBody.Find( _T("\r\n") );
	if ( nBreak == -1 )
	{
		nBreak = strBody.Find( _T("\n") );
		bWindowsEOL = false;
	}
	strResponse	= strBody.Left( nBreak + ( bWindowsEOL ? 2 : 1 ) );
	strBody = strBody.Mid( nBreak + ( bWindowsEOL ? 2 : 1 ) );

	for (;;)
	{
		int nStart = strBody.Find( _T("<%") );
		if ( nStart < 0 ) break;

		int nEnd = strBody.Find( _T("%>") );
		if ( nEnd < nStart ) break;

		CString strReplace = strBody.Mid( nStart + 2, nEnd - nStart - 2 );

		strReplace.TrimLeft();
		strReplace.TrimRight();

		if ( strReplace.CompareNoCase( _T("Client") ) == 0 )
			strReplace = MOD_CLIENT_NAME_T;
		else if ( strReplace.CompareNoCase( _T("SmartAgent") ) == 0 )
			strReplace = theApp.m_sSmartAgent;
		else if ( strReplace.CompareNoCase( _T("Name") ) == 0 )
			strReplace = pFile ? pFile->m_sName : _T("");
		else if ( strReplace.CompareNoCase( _T("SHA1") ) == 0 )
            strReplace = pFile ? pFile->m_oSHA1.toString() : _T("");
		else if ( strReplace.CompareNoCase( _T("URN") ) == 0 )
			strReplace = pFile ? pFile->m_oSHA1.toUrn() : _T("");
		else if ( strReplace.CompareNoCase( _T("Version") ) == 0 )
			strReplace = theApp.m_sVersion;
		else if ( strReplace.Find( _T("Neighbours") ) == 0 )
			strReplace = Neighbours.GetNeighbourList( strReplace.Right( strReplace.GetLength() - 11 ) );
		else if ( strReplace.CompareNoCase( _T("ListenIP") ) == 0 )
		{
			if ( Network.IsListening() )
			{
				strReplace.Format( _T("%s:%u"),
					(LPCTSTR)CString( inet_ntoa( Network.m_pHost.sin_addr ) ),
					htons( Network.m_pHost.sin_port ) );
			}
			else
				strReplace.Empty();
		}

		strBody = strBody.Left( nStart ) + strReplace + strBody.Mid( nEnd + 2 );
	}

	return strBody;
}

// The files the web remote and the upload server serve from the resources
// (Shareaza.cpp's WebResources). The favicon is the main icon's .ico file,
// which is what Windows rebuilds from the icon resources.
bool ResourceRequest(const CString& strPath, CBuffer& pResponse, CString& sHeader)
{
	static const struct
	{
		LPCTSTR		szPath;
		UINT		nID;
		const char*	pszType;
		LPCTSTR		szContentType;
	} WebResources[] =
	{
		{ _T("/style.css"),		IDR_HTML_STYLE,		"GZIP",		_T("text/css") },
		{ _T("/header_1.png"),	IDR_HOME_HEADER_1,	"PNG",		_T("image/png") },
		{ _T("/header_2.png"),	IDR_HOME_HEADER_2,	"PNG",		_T("image/png") },
		{ _T("/favicon.ico"),	IDR_MAINFRAME,		"ICOFILE",	_T("image/x-icon") },
	};

	for ( const auto& oResource : WebResources )
	{
		if ( strPath.Compare( oResource.szPath ) != 0 )
			continue;
		const LinuxResources::BlobEntry* pBlob = LinuxResources::FindBlob( oResource.nID, oResource.pszType );
		if ( ! pBlob )
			return false;
		if ( strcmp( oResource.pszType, "GZIP" ) == 0 )
			pResponse.Print( LoadHTML( NULL, oResource.nID ) );
		else
		{
			pResponse.EnsureBuffer( pBlob->nSize );
			memcpy( pResponse.m_pBuffer, pBlob->pData, pBlob->nSize );
			pResponse.m_nLength = (DWORD)pBlob->nSize;
		}
		sHeader.Format( _T("Content-Type: %s\r\n"), oResource.szContentType );
		return true;
	}
	return false;
}
