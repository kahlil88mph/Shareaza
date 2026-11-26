//
// HttpRequestCurl.cpp (Linux engine host): CHttpRequest's transfer over
// libcurl.
//
// On Windows CHttpRequest::OnRun fetches the URL with WinINet (InternetOpenUrl)
// on the request's own thread. This is the same transfer with libcurl, with
// WinINet's behaviour where the engine relies on it:
//  - redirects are followed, and the headers and status are the final
//    response's;
//  - no caching ("Pragma: no-cache", as INTERNET_FLAG_PRAGMA_NOCACHE adds);
//  - cookies only within the request unless EnableCookie( false );
//  - the body is not decoded: callers inflate it (InflateResponse);
//  - past LimitContentLength the transfer stops and the request fails
//    (status code 0), as WinINet's read loop leaves it;
//  - Cancel (the thread is told to stop) aborts the transfer.
// HTTP/1.1 is used, so the status line carries its reason phrase
// (GetStatusString).
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "Settings.h"
#include "HttpRequest.h"
#include "Buffer.h"

#include <curl/curl.h>
#include <functional>
#include <mutex>

namespace {

struct Transfer
{
	std::function< bool() > fnEnabled;	// CThreadImpl::IsThreadEnabled
	CBuffer*		pBody;
	DWORD			nLimit;
	bool			bOverLimit;
	CStringA		sStatusLine;
	std::vector< CStringA > oHeaders;	// of the latest response (after redirects)
};

size_t OnBody(char* p, size_t nSize, size_t nCount, void* pData)
{
	Transfer* t = static_cast< Transfer* >( pData );
	const size_t n = nSize * nCount;
	t->pBody->Add( p, n );
	if ( t->nLimit > 0 && t->pBody->m_nLength > t->nLimit )
	{
		t->bOverLimit = true;
		return 0;	// stops the transfer
	}
	return n;
}

size_t OnHeader(char* p, size_t nSize, size_t nCount, void* pData)
{
	Transfer* t = static_cast< Transfer* >( pData );
	const size_t n = nSize * nCount;
	CStringA sLine( p, (int)n );
	sLine.TrimRight( "\r\n" );
	if ( sLine.Left( 5 ) == "HTTP/" )
	{
		// A new response (the first, or one after a redirect or 100 Continue)
		t->sStatusLine = sLine;
		t->oHeaders.clear();
	}
	else if ( ! sLine.IsEmpty() )
		t->oHeaders.push_back( sLine );
	return n;
}

int OnProgress(void* pData, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	// Non-zero aborts: Cancel() told the thread to stop.
	return static_cast< Transfer* >( pData )->fnEnabled() ? 0 : 1;
}

} // namespace

void CHttpRequest::OnRun()
{
	ASSERT( m_sURL.GetLength() );
	ASSERT( m_pResponse == NULL );

	static std::once_flag oInit;
	std::call_once( oInit, [] { curl_global_init( CURL_GLOBAL_DEFAULT ); } );

	CURL* pCurl = curl_easy_init();
	if ( ! pCurl )
		return;

	CBuffer* pBody = new CBuffer();
	Transfer t = { [ this ] { return IsThreadEnabled(); }, pBody, m_nLimit, false, CStringA(), {} };

	const CStringA sURL( CT2CA( m_sURL, CP_UTF8 ) );
	const CStringA sAgent( CT2CA( Settings.SmartAgent(), CP_UTF8 ) );
	curl_easy_setopt( pCurl, CURLOPT_URL, (LPCSTR)sURL );
	curl_easy_setopt( pCurl, CURLOPT_USERAGENT, (LPCSTR)sAgent );
	curl_easy_setopt( pCurl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1 );
	curl_easy_setopt( pCurl, CURLOPT_FOLLOWLOCATION, 1L );
	curl_easy_setopt( pCurl, CURLOPT_MAXREDIRS, 10L );
	curl_easy_setopt( pCurl, CURLOPT_NOSIGNAL, 1L );
	curl_easy_setopt( pCurl, CURLOPT_CONNECTTIMEOUT, 30L );
	curl_easy_setopt( pCurl, CURLOPT_LOW_SPEED_LIMIT, 1L );		// give up after a minute without data
	curl_easy_setopt( pCurl, CURLOPT_LOW_SPEED_TIME, 60L );
	curl_easy_setopt( pCurl, CURLOPT_WRITEFUNCTION, OnBody );
	curl_easy_setopt( pCurl, CURLOPT_WRITEDATA, &t );
	curl_easy_setopt( pCurl, CURLOPT_HEADERFUNCTION, OnHeader );
	curl_easy_setopt( pCurl, CURLOPT_HEADERDATA, &t );
	curl_easy_setopt( pCurl, CURLOPT_XFERINFOFUNCTION, OnProgress );
	curl_easy_setopt( pCurl, CURLOPT_XFERINFODATA, &t );
	curl_easy_setopt( pCurl, CURLOPT_NOPROGRESS, 0L );
	if ( m_bUseCookie )
		curl_easy_setopt( pCurl, CURLOPT_COOKIEFILE, "" );		// in-memory cookies for this request

	curl_slist* pHeaders = curl_slist_append( NULL, "Pragma: no-cache" );
	for ( int nPos = 0; ; )
	{
		const CString sHeader = m_sRequestHeaders.Tokenize( _T("\r\n"), nPos );
		if ( nPos < 0 )
			break;
		if ( ! sHeader.IsEmpty() )
			pHeaders = curl_slist_append( pHeaders, (LPCSTR)CStringA( CT2CA( sHeader, CP_UTF8 ) ) );
	}
	curl_easy_setopt( pCurl, CURLOPT_HTTPHEADER, pHeaders );

	const CURLcode nResult = curl_easy_perform( pCurl );

	if ( nResult == CURLE_OK && IsThreadEnabled() && ! t.bOverLimit )
	{
		// "HTTP/1.1 200 OK" -> "OK"
		int nSpace = t.sStatusLine.Find( ' ' );
		nSpace = nSpace < 0 ? -1 : t.sStatusLine.Find( ' ', nSpace + 1 );
		m_sStatusString = nSpace < 0 ? CString() : CString( CA2T( t.sStatusLine.Mid( nSpace + 1 ), CP_UTF8 ) );

		for ( const CStringA& sLine : t.oHeaders )
		{
			const CString strHeader( CA2T( sLine, CP_UTF8 ) );
			const int nColon = strHeader.Find( ':' );
			if ( nColon > 0 )
			{
				CString strValue, strName = strHeader.Left( nColon );
				strName.Trim();
				while ( m_pResponseHeaders.Lookup( strName, strValue ) )
					strName += _T('_');
				strValue = strHeader.Mid( nColon + 1 );
				strValue.Trim();
				m_pResponseHeaders.SetAt( strName, strValue );
			}
		}

		long nCode = 0;
		curl_easy_getinfo( pCurl, CURLINFO_RESPONSE_CODE, &nCode );
		m_pResponse = pBody;
		pBody = NULL;
		m_nStatusCode = (int)nCode;
	}
	else if ( nResult != CURLE_OK && nResult != CURLE_ABORTED_BY_CALLBACK && nResult != CURLE_WRITE_ERROR )
	{
		theApp.Message( MSG_DEBUG, _T("HTTP request failed: %s (%hs)"), (LPCTSTR)m_sURL, curl_easy_strerror( nResult ) );
	}
	else if ( t.bOverLimit )
	{
		// WinINet's loop stops here too, keeping what it read without a status
		m_pResponse = pBody;
		pBody = NULL;
	}

	delete pBody;
	curl_slist_free_all( pHeaders );
	curl_easy_cleanup( pCurl );
}
