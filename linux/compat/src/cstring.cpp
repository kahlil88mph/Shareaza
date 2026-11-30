// Resource string table for CString::LoadString (Linux compatibility layer).

#include <compat/cstring.h>
#include <map>
#include <mutex>

namespace compat {

namespace {
	std::mutex g_oLock;
	const wchar_t* (*g_pfnSource)(UINT) = NULL;	// set during static initialisation
	std::map< UINT, std::wstring >& Table()
	{
		static std::map< UINT, std::wstring > t;
		return t;
	}
}

const wchar_t* GetResourceString(UINT nID)
{
	std::lock_guard< std::mutex > l( g_oLock );
	auto i = Table().find( nID );
	if ( i != Table().end() )
		return i->second.c_str();
	return g_pfnSource ? g_pfnSource( nID ) : NULL;
}

void SetResourceStringSource(const wchar_t* (*pfnFind)(UINT nID))
{
	std::lock_guard< std::mutex > l( g_oLock );
	g_pfnSource = pfnFind;
}

void SetResourceString(UINT nID, const wchar_t* pszText)
{
	std::lock_guard< std::mutex > l( g_oLock );
	Table()[ nID ] = pszText ? pszText : L"";
}

} // namespace compat
