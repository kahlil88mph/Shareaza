//
// ShareazaHostRun.cpp (Linux engine host): starting, running and stopping
// the engine.
//
// On Windows three places run the engine: CShareazaApp::InitInstance loads
// it (settings, schemas, security, host cache, downloads, library...), the
// main window's one-second timer keeps it going (statistics, the search
// windows' timers, deleting files that were busy, saving state, the disk
// and connection checks), and ExitInstance stops and saves it. The Linux
// host does the engine's part of each, in the same order, without the
// windows: Start, OnTimer and Stop. Run calls OnTimer once a second until
// RequestStop.
//
// Left out, as Windows-only: the splash screen, skins, fonts, emoticons and
// flags, the tray, shell integration, and the update checker (it offers
// Windows installers).
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "StdAfx.h"
#include "Shareaza.h"
#include "Settings.h"
#include "BTClients.h"
#include "BTTrackerRequest.h"
#include "ChatCore.h"
#include "Connection.h"
#include "DCClients.h"
#include "DiscoveryServices.h"
#include "DownloadGroups.h"
#include "Downloads.h"
#include "EDClients.h"
#include "GProfile.h"
#include "HostCache.h"
#include "Library.h"
#include "LibraryBuilder.h"
#include "Network.h"
#include "QueryHashMaster.h"
#include "Schema.h"
#include "SchemaCache.h"
#include "Security.h"
#include "Statistics.h"
#include "ThumbCache.h"
#include "TlsClient.h"
#include "TlsPolicy.h"
#include "Transfers.h"
#include "UploadQueues.h"
#include "Uploads.h"
#include "VendorCache.h"
#include "BrowseSessions.h"
#include "PrivateChats.h"
#include "SearchSessions.h"

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace {
	std::mutex g_oRunLock;
	std::condition_variable g_oRunWake;
	bool g_bStopRequested = false;

	// The file types a setting lists by default: the schemas' extensions.
	void DefaultTypes(string_set* pSet, std::initializer_list< LPCTSTR > oSchemas)
	{
		if ( pSet->size() )
			return;
		CString sTypeFilter;
		for ( LPCTSTR pszURI : oSchemas )
			if ( CSchemaPtr pSchema = SchemaCache.Get( pszURI ) )
				sTypeFilter += pSchema->GetFilterSet();
		CSettings::LoadSet( pSet, sTypeFilter );
	}
}

BOOL CShareazaApp::Start()
{
	m_bInteractive = true;

	Settings.Load();

	if ( ! Network.Init() )
	{
		Message( MSG_ERROR, _T("Failed to initialize sockets.") );
		return FALSE;
	}
	if ( ! CTlsClient::Startup() )
		Message( MSG_ERROR, IDS_TLS_CREDENTIALS_FAILED );

	PurgeDeletes();
	CThumbCache::InitDatabase();

	if ( SchemaCache.Load() < 46 )
	{
		Message( MSG_ERROR, _T("Failed to load the metadata schemas from %s\\Schemas."), (LPCTSTR)Settings.General.Path );
		return FALSE;
	}
	DefaultTypes( &Settings.MediaPlayer.FileTypes, { CSchema::uriAudio, CSchema::uriVideo } );
	DefaultTypes( &Settings.Library.SafeExecute, { CSchema::uriArchive, CSchema::uriAudio, CSchema::uriVideo,
		CSchema::uriBook, CSchema::uriCollection, CSchema::uriImage, CSchema::uriBitTorrent } );

	VendorCache.Load();
	MyProfile.Load();
	Security.Load();
	LoadTlsTrust();
	AdultFilter.Load();
	MessageFilter.Load();
	QueryHashMaster.Create();
	HostCache.Load();
	DiscoveryServices.Load();

	Downloads.Load();
	UploadQueues.Load();
	Library.Load();
	SearchSessions.Load();		// the search windows (WindowManager on Windows)

	m_bLive = true;
	Settings.Save();

	// The main window connects once it is up; on the first run Windows
	// leaves that to the QuickStart wizard.
	if ( Settings.Connection.AutoConnect && ! Settings.Live.FirstRun )
		Network.Connect( TRUE );

	return TRUE;
}

void CShareazaApp::OnTimer()
{
	static DWORD tLast5SecInterval = 0;
	static DWORD tLast60SecInterval = 0;
	const DWORD tNow = static_cast< DWORD >( time( NULL ) );

	SearchSessions.OnRun();		// the search windows' timers
	Statistics.Update();

	if ( tNow - tLast5SecInterval > 5 )
	{
		tLast5SecInterval = tNow;
		PurgeDeletes();

		if ( tNow - tLast60SecInterval > 60 )
		{
			tLast60SecInterval = tNow;
			SearchSessions.Save();	// CMainWnd::SaveState saves the windows
			LocalSystemChecks();
		}
	}
}

// CMainWnd::LocalSystemChecks without its dialogs: stop downloads when the
// disk fills up, and drop and restore the network with the Internet link.
void CShareazaApp::LocalSystemChecks()
{
	static DWORD nConnectionFailCount = 0;

	if ( ! Settings.Live.DiskSpaceStop &&
		! Downloads.IsSpaceAvailable( (QWORD)Settings.General.DiskSpaceStop * 1024 * 1024 ) )
	{
		CSingleLock pLock( &Transfers.m_pSection );
		if ( pLock.Lock( 250 ) )
		{
			Settings.Live.DiskSpaceStop = TRUE;
			Downloads.PauseAll();
			Message( MSG_ERROR, _T("The download folder's disk is nearly full: downloads are paused.") );
		}
	}
	if ( ! Settings.Live.DiskSpaceWarning &&
		! Downloads.IsSpaceAvailable( (QWORD)Settings.General.DiskSpaceWarning * 1024 * 1024 ) )
	{
		Settings.Live.DiskSpaceWarning = TRUE;
		Message( MSG_NOTICE, _T("The download folder's disk is getting full.") );
	}

	if ( Settings.Connection.DetectConnectionLoss )
	{
		if ( Network.IsConnected() )
		{
			if ( Network.IsAvailable() || Network.IsWellConnected() )
				nConnectionFailCount = 0;
			else if ( ++nConnectionFailCount > 1 )
			{
				Message( MSG_ERROR, _T("Internet disconnection detected- shutting down network") );
				Network.Disconnect();
			}
		}
		else if ( nConnectionFailCount > 0 && Settings.Connection.DetectConnectionReset && Network.IsAvailable() )
		{
			nConnectionFailCount = 0;
			Message( MSG_ERROR, _T("Internet reconnect detected- restarting network") );
			Network.Connect( TRUE );
		}
	}
}

void CShareazaApp::Run()
{
	auto tNext = std::chrono::steady_clock::now();
	for ( ;; )
	{
		tNext += std::chrono::seconds( 1 );
		{
			std::unique_lock< std::mutex > l( g_oRunLock );
			if ( g_oRunWake.wait_until( l, tNext, [] { return g_bStopRequested; } ) )
				break;
		}
		OnTimer();
		// After a long pause (a suspended machine) do not run the missed ticks
		const auto tNow = std::chrono::steady_clock::now();
		if ( tNow > tNext + std::chrono::seconds( 5 ) )
			tNext = tNow;
	}
}

void CShareazaApp::RequestStop()
{
	// Safe from a signal handler's thread, not from the handler itself:
	// see shareaza-daemon, which waits for signals with sigwait.
	std::lock_guard< std::mutex > l( g_oRunLock );
	g_bStopRequested = true;
	g_oRunWake.notify_all();
}

void CShareazaApp::Stop()
{
	m_bClosing = true;

	if ( m_bInteractive )
	{
		DiscoveryServices.Stop();
		Network.Disconnect();

		LibraryBuilder.CloseThread();
		Library.CloseThread();

		Transfers.StopThread();
		Downloads.CloseTransfers();
		CConnection::WaitForTlsJobs( 15000 );
		CTlsClient::Cleanup();

		Uploads.Clear( FALSE );
		BTClients.Clear();
		DCClients.Clear();
		EDClients.Clear();

		if ( m_bLive )
		{
			SearchSessions.Save();
			Downloads.Save();
			DownloadGroups.Save();
			Library.Save();
			Security.Save();
			SaveTlsTrustAtExit();
			HostCache.Save();
			UploadQueues.Save();
			DiscoveryServices.Save();
			Settings.Save( TRUE );
		}

		// The windows close before the engine is cleared on Windows
		SearchSessions.CloseAll();
		BrowseSessions.CloseAll();
		{
			CSingleLock pLock( &ChatCore.m_pSection, TRUE );
			PrivateChats.CloseAll();
		}

		DiscoveryServices.Clear();
		HostCache.Clear();
		Downloads.Clear( true );
		TrackerRequests.Clear();
		Library.Clear();
		Network.Clear();
	}

	SchemaCache.Clear();
	m_bLive = false;
	m_bInteractive = false;
}
