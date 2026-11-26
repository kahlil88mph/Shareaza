//
// RegExpLinux.cpp (Linux engine host): the RegExp library.
//
// On Windows RegExp is its own DLL (RegExp/RegExp.cpp, std::tr1::wregex) so
// the engine and plugins share it. Linux builds the same two functions into
// the engine: ECMAScript syntax, case-insensitive, any error is "no match".
// Used by the security rules, the search result filter and album folders.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"

#include <regex>

namespace RegExp
{

BOOL Match(LPCTSTR szRegExp, LPCTSTR szContent)
{
	try
	{
		const std::wregex oPattern( szRegExp, std::regex_constants::ECMAScript | std::regex_constants::icase );
		return std::regex_search( std::wstring( szContent ), oPattern ) ? TRUE : FALSE;
	}
	catch ( ... )
	{
	}
	return FALSE;
}

// The whole match and each group, as consecutive NUL-terminated strings in
// one GlobalAlloc block (the caller frees it with GlobalFree).
size_t Split(LPCTSTR szRegExp, LPCTSTR szContent, LPTSTR* pszResult)
{
	try
	{
		const std::wregex oPattern( szRegExp, std::regex_constants::ECMAScript | std::regex_constants::icase );
		const std::wstring sContent( szContent );
		std::wsmatch oResults;
		if ( std::regex_search( sContent, oResults, oPattern ) )
		{
			const size_t nCount = oResults.size();
			size_t nLength = 0;
			for ( size_t i = 0; i < nCount; ++i )
				nLength += oResults.str( i ).size() + 1;
			if ( LPTSTR p = (LPTSTR)GlobalAlloc( GPTR, nLength * sizeof( wchar_t ) ) )
			{
				*pszResult = p;
				for ( size_t i = 0; i < nCount; ++i )
				{
					const std::wstring s = oResults.str( i );
					wmemcpy( p, s.c_str(), s.size() + 1 );
					p += s.size() + 1;
				}
				return nCount;
			}
		}
	}
	catch ( ... )
	{
	}
	*pszResult = NULL;
	return 0;
}

} // namespace RegExp
