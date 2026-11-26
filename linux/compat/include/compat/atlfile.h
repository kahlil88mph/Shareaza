//
// atlfile.h (Linux compatibility layer): ATL's CAtlFile over the compat file
// handles. Methods return HRESULTs, as ATL's do.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#pragma once

#include "handles.h"
#include "ole.h"

class CAtlFile
{
public:
	CAtlFile() : m_h( INVALID_HANDLE_VALUE ) {}
	~CAtlFile() { Close(); }

	HRESULT Create(LPCTSTR szFilename, DWORD dwDesiredAccess, DWORD dwShareMode, DWORD dwCreationDisposition,
		DWORD dwFlagsAndAttributes = FILE_ATTRIBUTE_NORMAL, LPSECURITY_ATTRIBUTES lpsa = NULL, HANDLE hTemplateFile = NULL)
	{
		Close();
		m_h = ::CreateFileW( szFilename, dwDesiredAccess, dwShareMode, lpsa, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile );
		return m_h == INVALID_HANDLE_VALUE ? LastError() : S_OK;
	}
	HRESULT Read(LPVOID pBuffer, DWORD nBufSize, DWORD& nBytesRead)
	{
		nBytesRead = 0;
		return ::ReadFile( m_h, pBuffer, nBufSize, &nBytesRead, NULL ) ? S_OK : LastError();
	}
	HRESULT Read(LPVOID pBuffer, DWORD nBufSize)
	{
		DWORD n = 0;
		const HRESULT hr = Read( pBuffer, nBufSize, n );
		return FAILED( hr ) ? hr : ( n == nBufSize ? S_OK : HRESULT_FROM_WIN32( ERROR_HANDLE_EOF ) );
	}
	HRESULT Write(LPCVOID pBuffer, DWORD nBufSize, DWORD* pnBytesWritten = NULL)
	{
		DWORD n = 0;
		const BOOL b = ::WriteFile( m_h, pBuffer, nBufSize, &n, NULL );
		if ( pnBytesWritten ) *pnBytesWritten = n;
		return b ? S_OK : LastError();
	}
	HRESULT Seek(LONGLONG nOffset, DWORD dwFrom = FILE_CURRENT)
	{
		LARGE_INTEGER li;
		li.QuadPart = nOffset;
		return ::SetFilePointerEx( m_h, li, NULL, dwFrom ) ? S_OK : LastError();
	}
	HRESULT GetPosition(ULONGLONG& nPos) const
	{
		LARGE_INTEGER li = {}, liNew = {};
		if ( ! ::SetFilePointerEx( m_h, li, &liNew, FILE_CURRENT ) )
			return LastError();
		nPos = (ULONGLONG)liNew.QuadPart;
		return S_OK;
	}
	HRESULT GetSize(ULONGLONG& nLen) const
	{
		LARGE_INTEGER li = {};
		if ( ! ::GetFileSizeEx( m_h, &li ) )
			return LastError();
		nLen = (ULONGLONG)li.QuadPart;
		return S_OK;
	}
	HRESULT Flush() { return ::FlushFileBuffers( m_h ) ? S_OK : LastError(); }
	void Close()
	{
		if ( m_h != INVALID_HANDLE_VALUE )
			::CloseHandle( m_h );
		m_h = INVALID_HANDLE_VALUE;
	}
	operator HANDLE() const { return m_h; }

private:
	static HRESULT LastError()
	{
		const DWORD n = ::GetLastError();
		return n ? HRESULT_FROM_WIN32( n ) : E_FAIL;
	}
	HANDLE m_h;
	CAtlFile(const CAtlFile&);
	CAtlFile& operator=(const CAtlFile&);
};
