//
// TlsLinux.cpp (Linux engine host): the TLS session and certificate checks
// over OpenSSL.
//
// On Windows CTlsClient runs a TLS session over Schannel (TlsClient.cpp) and
// TlsVerify.cpp evaluates server certificates with wincrypt. Linux does both
// with OpenSSL, behind the same interface (TlsClient.h, TlsVerify.h) and with
// the same results: one SSL object per session over two memory BIOs, so the
// caller still moves every byte between the socket and the session, and the
// Windows status codes (TlsPlatform.h) for every failure, so the code that
// turns a status into a certificate problem is shared.
//
// What differs from Schannel:
// - The trusted roots are OpenSSL's default paths (the system's CA bundle,
//   or SSL_CERT_FILE / SSL_CERT_DIR), not the Windows certificate store.
// - Revocation is not checked: OpenSSL fetches no CRLs and asks no OCSP
//   responders. Schannel's check fails soft, so the only case this loses is
//   a certificate the issuer has revoked.
// - The protocol versions and ciphers are OpenSSL's defaults (its security
//   level and the system's crypto policy) rather than Windows policy.
// - A TLS 1.2 server's renegotiation request is refused as on Windows (the
//   session fails with SEC_E_UNSUPPORTED_FUNCTION), but OpenSSL first sends
//   a no_renegotiation warning.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "TlsClient.h"
#include "TlsVerify.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <arpa/inet.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>

// A peer certificate: the leaf and the chain the server sent (leaf first),
// shared by the session and the verification jobs that duplicated it.
struct CTlsCertificate
{
	std::atomic< long >	nRef;
	X509*				pLeaf;
	STACK_OF(X509)*		pChain;
};

namespace
{
	// Received bytes OpenSSL has not consumed, in any state. A record is at
	// most 16 KiB plus overhead, so a buffer this large means the peer is
	// misbehaving.
	const size_t TLS_MAX_INPUT = 1024 * 1024;

	// The process-wide contexts, indexed by TlsCred.
	std::mutex	g_oCtxLock;
	SSL_CTX*	g_pCtx[ 2 ] = { NULL, NULL };

	size_t CredIndex(TlsCred nCred)
	{
		return nCred == TlsCred::Manual ? 1 : 0;
	}

	SSL_CTX* CreateContext(bool bValidating)
	{
		SSL_CTX* pCtx = SSL_CTX_new( TLS_client_method() );
		if ( ! pCtx )
			return NULL;
		// A renegotiation could change the peer's identity: refused (see OnMessage).
		SSL_CTX_set_options( pCtx, SSL_OP_NO_RENEGOTIATION );
		// The default paths make the store Validating sessions check against and
		// VerifyServerCertificate evaluates with. A Manual session only reports the
		// certificate, but loads them too: its verification jobs use the same store.
		if ( SSL_CTX_set_default_verify_paths( pCtx ) != 1 )
		{
			SSL_CTX_free( pCtx );
			return NULL;
		}
		SSL_CTX_set_verify( pCtx, bValidating ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, NULL );
		return pCtx;
	}

	// Call with g_oCtxLock held.
	bool StartupLocked()
	{
		if ( g_pCtx[ 0 ] && g_pCtx[ 1 ] )
			return true;
		SSL_CTX* pValidating = CreateContext( true );
		SSL_CTX* pManual = pValidating ? CreateContext( false ) : NULL;
		if ( ! pManual )
		{
			SSL_CTX_free( pValidating );
			return false;
		}
		g_pCtx[ CredIndex( TlsCred::Validating ) ] = pValidating;
		g_pCtx[ CredIndex( TlsCred::Manual ) ] = pManual;
		return true;
	}

	std::string Narrow(const std::wstring& s)
	{
		std::string sOut;
		const int n = WideCharToMultiByte( CP_UTF8, 0, s.c_str(), static_cast< int >( s.size() ), NULL, 0, NULL, NULL );
		if ( n > 0 )
		{
			sOut.resize( n );
			WideCharToMultiByte( CP_UTF8, 0, s.c_str(), static_cast< int >( s.size() ), &sOut[ 0 ], n, NULL, NULL );
		}
		return sOut;
	}

	bool IsIpLiteral(const std::string& sHost)
	{
		in6_addr oAddress;
		return inet_pton( AF_INET, sHost.c_str(), &oAddress ) == 1 ||
			inet_pton( AF_INET6, sHost.c_str(), &oAddress ) == 1;
	}

	// Checks the name the certificate must carry: a DNS name, or an address
	// for an IP literal. Partial wildcards ("w*.example.com") do not match,
	// as on Windows.
	bool SetExpectedHost(X509_VERIFY_PARAM* pParam, const std::string& sHost)
	{
		X509_VERIFY_PARAM_set_hostflags( pParam, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS );
		if ( IsIpLiteral( sHost ) )
			return X509_VERIFY_PARAM_set1_ip_asc( pParam, sHost.c_str() ) == 1;
		return X509_VERIFY_PARAM_set1_host( pParam, sHost.c_str(), sHost.size() ) == 1;
	}

	// The Windows code for a certificate verification error, as Schannel
	// reports it for a failed handshake. ProblemFromStatus maps each to its
	// TlsCertProblem; none is SEC_E_CERT_UNKNOWN, which CTlsClient keeps for a
	// session used before it was accepted.
	SECURITY_STATUS StatusFromVerifyError(long nError)
	{
		switch ( nError )
		{
		case X509_V_OK:
			return SEC_E_OK;

		case X509_V_ERR_CERT_HAS_EXPIRED:
		case X509_V_ERR_CERT_NOT_YET_VALID:
		case X509_V_ERR_ERROR_IN_CERT_NOT_BEFORE_FIELD:
		case X509_V_ERR_ERROR_IN_CERT_NOT_AFTER_FIELD:
			return SEC_E_CERT_EXPIRED;

		case X509_V_ERR_HOSTNAME_MISMATCH:
		case X509_V_ERR_IP_ADDRESS_MISMATCH:
			return SEC_E_WRONG_PRINCIPAL;

		case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
		case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
		case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
		case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY:
		case X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE:
		case X509_V_ERR_CERT_UNTRUSTED:
		case X509_V_ERR_CERT_REJECTED:
			return SEC_E_UNTRUSTED_ROOT;

		// A name-constraint violation: an authority issued a name it is not trusted for
		case X509_V_ERR_PERMITTED_VIOLATION:
		case X509_V_ERR_EXCLUDED_VIOLATION:
		case X509_V_ERR_SUBTREE_MINMAX:
		case X509_V_ERR_UNSUPPORTED_NAME_SYNTAX:
			return CERT_E_INVALID_NAME;

		case X509_V_ERR_CERT_REVOKED:
			return CRYPT_E_REVOKED;

		case X509_V_ERR_INVALID_PURPOSE:
			return SEC_E_CERT_WRONG_USAGE;
		case X509_V_ERR_PATH_LENGTH_EXCEEDED:
			return CERT_E_PATHLENCONST;
		case X509_V_ERR_INVALID_CA:
			return TRUST_E_BASIC_CONSTRAINTS;
		case X509_V_ERR_UNHANDLED_CRITICAL_EXTENSION:
			return CERT_E_CRITICAL;
		case X509_V_ERR_CERT_SIGNATURE_FAILURE:
		case X509_V_ERR_CRL_SIGNATURE_FAILURE:
			return TRUST_E_CERT_SIGNATURE;

		default:
			// Weak keys and digests, malformed certificates, and anything else
			return CERT_E_MALFORMED;
		}
	}

	// Moves the queued bytes of a memory BIO to the end of oSend.
	void TakeBio(BIO* pBio, std::vector<BYTE>& oSend)
	{
		char* pData = NULL;
		const long nData = BIO_get_mem_data( pBio, &pData );
		if ( nData > 0 && pData )
			oSend.insert( oSend.end(), reinterpret_cast< const BYTE* >( pData ), reinterpret_cast< const BYTE* >( pData ) + nData );
		BIO_reset( pBio );
	}

	CTlsCertificate* NewCertificate(SSL* pSsl)
	{
		X509* pLeaf = SSL_get1_peer_certificate( pSsl );
		if ( ! pLeaf )
			return NULL;
		CTlsCertificate* pCert = new CTlsCertificate;
		pCert->nRef = 1;
		pCert->pLeaf = pLeaf;
		STACK_OF(X509)* pChain = SSL_get_peer_cert_chain( pSsl );
		pCert->pChain = pChain ? X509_chain_up_ref( pChain ) : NULL;
		return pCert;
	}
}

PCCERT_CONTEXT CertDuplicateCertificateContext(PCCERT_CONTEXT pCert)
{
	if ( pCert )
		const_cast< CTlsCertificate* >( pCert )->nRef.fetch_add( 1 );
	return pCert;
}

BOOL CertFreeCertificateContext(PCCERT_CONTEXT pCert)
{
	if ( pCert && const_cast< CTlsCertificate* >( pCert )->nRef.fetch_sub( 1 ) == 1 )
	{
		X509_free( pCert->pLeaf );
		if ( pCert->pChain )
			OSSL_STACK_OF_X509_free( pCert->pChain );
		delete pCert;
	}
	return TRUE;
}

// As on Windows: the chain (the intermediates the server sent), the
// server-authentication usage, the dates and the host name, against the
// trusted roots, with the security level OpenSSL applies to a handshake
// (weak keys and digests are TlsCertProblem::Other, as Windows' weak-crypto
// policy makes them). No revocation check: see the top of this file.
TlsCertProblem VerifyServerCertificate(PCCERT_CONTEXT pCert, const std::wstring& sHost)
{
	if ( pCert == NULL || sHost.empty() )
		return TlsCertProblem::Unverifiable;

	X509_STORE* pStore = NULL;
	int nLevel = 0;
	{
		std::lock_guard< std::mutex > oLock( g_oCtxLock );
		if ( StartupLocked() )
		{
			SSL_CTX* pCtx = g_pCtx[ CredIndex( TlsCred::Validating ) ];
			pStore = SSL_CTX_get_cert_store( pCtx );
			nLevel = SSL_CTX_get_security_level( pCtx );
			if ( pStore && X509_STORE_up_ref( pStore ) != 1 )
				pStore = NULL;
		}
	}
	if ( ! pStore )
		return TlsCertProblem::Unverifiable;

	TlsCertProblem nProblem = TlsCertProblem::Unverifiable;
	const std::string sName = Narrow( sHost );
	if ( X509_STORE_CTX* pCtx = X509_STORE_CTX_new() )
	{
		if ( X509_STORE_CTX_init( pCtx, pStore, pCert->pLeaf, pCert->pChain ) == 1 &&
			X509_STORE_CTX_set_purpose( pCtx, X509_PURPOSE_SSL_SERVER ) == 1 &&
			SetExpectedHost( X509_STORE_CTX_get0_param( pCtx ), sName ) )
		{
			X509_VERIFY_PARAM_set_auth_level( X509_STORE_CTX_get0_param( pCtx ), nLevel );
			const int nResult = X509_verify_cert( pCtx );
			if ( nResult == 1 )
				nProblem = TlsCertProblem::None;
			else if ( nResult == 0 )
			{
				nProblem = ProblemFromStatus( StatusFromVerifyError( X509_STORE_CTX_get_error( pCtx ) ) );
				if ( nProblem == TlsCertProblem::None )
					nProblem = TlsCertProblem::Other;
			}
		}
		X509_STORE_CTX_free( pCtx );
	}
	X509_STORE_free( pStore );
	ERR_clear_error();
	return nProblem;
}

std::wstring CertFingerprintSha256(PCCERT_CONTEXT pCert)
{
	if ( pCert == NULL )
		return std::wstring();
	unsigned char pHash[ EVP_MAX_MD_SIZE ];
	unsigned int nHash = 0;
	if ( X509_digest( pCert->pLeaf, EVP_sha256(), pHash, &nHash ) != 1 || nHash != 32 )
		return std::wstring();
	static const wchar_t szDigits[] = L"0123456789ABCDEF";
	std::wstring sHex;
	sHex.reserve( 64 );
	for ( unsigned int i = 0 ; i < nHash ; ++i )
	{
		sHex += szDigits[ pHash[ i ] >> 4 ];
		sHex += szDigits[ pHash[ i ] & 0x0F ];
	}
	return sHex;
}

bool CTlsClient::Startup()
{
	std::lock_guard< std::mutex > oLock( g_oCtxLock );
	return StartupLocked();
}

void CTlsClient::Cleanup()
{
	// A session still alive keeps its context: SSL_new took a reference.
	std::lock_guard< std::mutex > oLock( g_oCtxLock );
	for ( SSL_CTX*& pCtx : g_pCtx )
	{
		SSL_CTX_free( pCtx );
		pCtx = NULL;
	}
}

CTlsClient::CTlsClient(TlsCred nCred, const std::wstring& sHost)
	: m_nCred			( nCred )
	, m_sHost			( sHost )
	, m_nState			( State::Initial )
	, m_nStatus			( SEC_E_OK )
	, m_pSsl			( NULL )
	, m_pIn				( NULL )
	, m_pOut			( NULL )
	, m_bRenegotiation	( false )
	, m_pPeerCert		( NULL )
	, m_nProtocol		( 0 )
	, m_nCipherProtocol	( 0 )
	, m_bAccepted		( false )
	, m_bShutdown		( false )
	, m_nPostHandshake	( 0 )
{
}

CTlsClient::~CTlsClient()
{
	if ( m_pPeerCert )
		CertFreeCertificateContext( m_pPeerCert );
	if ( m_pSsl )
		SSL_free( m_pSsl );		// frees both BIOs
}

TlsResult CTlsClient::Start(std::vector<BYTE>& oSend)
{
	if ( m_nState != State::Initial )
		return Fail( SEC_E_INVALID_HANDLE );
	if ( m_sHost.empty() )
		return Fail( SEC_E_INVALID_PARAMETER );
	const std::string sHost = Narrow( m_sHost );
	if ( sHost.empty() || sHost.find( '\0' ) != std::string::npos )
		return Fail( SEC_E_INVALID_PARAMETER );

	{
		std::lock_guard< std::mutex > oLock( g_oCtxLock );
		if ( StartupLocked() )
			m_pSsl = SSL_new( g_pCtx[ CredIndex( m_nCred ) ] );
	}
	if ( ! m_pSsl )
		return Fail( SEC_E_NO_CREDENTIALS );

	m_pIn = BIO_new( BIO_s_mem() );
	m_pOut = BIO_new( BIO_s_mem() );
	if ( ! m_pIn || ! m_pOut )
	{
		BIO_free( m_pIn );
		BIO_free( m_pOut );
		m_pIn = m_pOut = NULL;
		return Fail( SEC_E_INTERNAL_ERROR );
	}
	// An empty input BIO means "wait for more", never end of file.
	BIO_set_mem_eof_return( m_pIn, -1 );
	SSL_set_bio( m_pSsl, m_pIn, m_pOut );
	SSL_set_connect_state( m_pSsl );
	SSL_set_msg_callback( m_pSsl, &CTlsClient::OnMessage );
	SSL_set_msg_callback_arg( m_pSsl, this );

	// Server Name Indication for a name, never for an address (RFC 6066).
	// A Validating session checks the certificate against the same name.
	const bool bAddress = IsIpLiteral( sHost );
	if ( ! bAddress && SSL_set_tlsext_host_name( m_pSsl, sHost.c_str() ) != 1 )
		return Fail( SEC_E_INVALID_PARAMETER );
	if ( m_nCred == TlsCred::Validating && ! SetExpectedHost( SSL_get0_param( m_pSsl ), sHost ) )
		return Fail( SEC_E_INVALID_PARAMETER );

	ERR_clear_error();
	const int nResult = SSL_do_handshake( m_pSsl );
	const int nError = SSL_get_error( m_pSsl, nResult );
	if ( nResult == 1 || nError != SSL_ERROR_WANT_READ )
		return Fail( nResult == 1 ? SEC_E_INTERNAL_ERROR : FailureStatus( nError ) );
	TakeOutput( oSend );

	m_nStatus = SEC_I_CONTINUE_NEEDED;
	m_nState = State::Handshaking;
	return TlsResult::NeedMore;
}

TlsResult CTlsClient::Handshake(const BYTE* pIn, size_t nIn, std::vector<BYTE>& oSend)
{
	switch ( m_nState )
	{
	case State::Failed:
		return TlsResult::Failed;
	case State::Handshaking:
		break;
	default:
		// Before Start(), or once established: received bytes go to Decrypt().
		return Fail( SEC_E_INVALID_HANDLE );
	}

	if ( nIn > TLS_MAX_INPUT - BIO_ctrl_pending( m_pIn ) )
		return Fail( SEC_E_ILLEGAL_MESSAGE );
	if ( nIn && BIO_write( m_pIn, pIn, static_cast< int >( nIn ) ) != static_cast< int >( nIn ) )
		return Fail( SEC_E_INTERNAL_ERROR );

	ERR_clear_error();
	const int nResult = SSL_do_handshake( m_pSsl );
	if ( nResult == 1 )
	{
		TakeOutput( oSend );
		return Establish();
	}
	const int nError = SSL_get_error( m_pSsl, nResult );
	// An alert OpenSSL sends about a failure goes out too, as Schannel's does.
	TakeOutput( oSend );
	if ( nError == SSL_ERROR_WANT_READ )
	{
		m_nStatus = SEC_I_CONTINUE_NEEDED;
		return TlsResult::NeedMore;
	}
	return Fail( FailureStatus( nError ) );
}

TlsResult CTlsClient::Encrypt(const BYTE* p, size_t n, std::vector<BYTE>& oSend)
{
	switch ( m_nState )
	{
	case State::Failed:
		return TlsResult::Failed;
	case State::Closed:
		return TlsResult::Closed;
	case State::Renegotiating:
		return m_bShutdown ? TlsResult::Closed : TlsResult::NeedMore;
	case State::Established:
		break;
	default:
		return Fail( SEC_E_INVALID_HANDLE );
	}
	if ( m_bShutdown )
		return TlsResult::Closed;
	if ( ! m_bAccepted )
		return Fail( SEC_E_CERT_UNKNOWN );

	// The output BIO is memory, so every write completes: OpenSSL splits the
	// data into records of at most 16 KiB.
	const size_t nStart = oSend.size();
	size_t nDone = 0;
	while ( nDone < n )
	{
		const int nPart = static_cast< int >( ( std::min )( n - nDone, static_cast< size_t >( 1 << 20 ) ) );
		ERR_clear_error();
		const int nWritten = SSL_write( m_pSsl, p + nDone, nPart );
		if ( nWritten <= 0 )
		{
			const int nError = SSL_get_error( m_pSsl, nWritten );
			BIO_reset( m_pOut );
			oSend.resize( nStart );
			return Fail( FailureStatus( nError ) );
		}
		nDone += static_cast< size_t >( nWritten );
	}
	TakeOutput( oSend );

	m_nStatus = SEC_E_OK;
	return TlsResult::Ok;
}

TlsResult CTlsClient::Decrypt(const BYTE* pIn, size_t nIn, std::vector<BYTE>& oPlain, std::vector<BYTE>& oSend)
{
	switch ( m_nState )
	{
	case State::Failed:
		return TlsResult::Failed;
	case State::Closed:
		return TlsResult::Closed;
	case State::Established:
	case State::Renegotiating:
		break;
	default:
		return Fail( SEC_E_INVALID_HANDLE );
	}
	if ( ! m_bAccepted )
		return Fail( SEC_E_CERT_UNKNOWN );

	// As on Windows: the input is buffered in slices no larger than the space
	// left, each decrypted before the next, and only an unconsumed buffer that
	// fills the cap fails the session.
	const size_t nPlain = oPlain.size();
	size_t nDone = 0;
	do
	{
		const size_t nTake = ( std::min )( nIn - nDone, TLS_MAX_INPUT - BIO_ctrl_pending( m_pIn ) );
		if ( nTake == 0 && nDone < nIn )
			return Fail( SEC_E_ILLEGAL_MESSAGE );
		if ( nTake && BIO_write( m_pIn, pIn + nDone, static_cast< int >( nTake ) ) != static_cast< int >( nTake ) )
			return Fail( SEC_E_INTERNAL_ERROR );
		nDone += nTake;

		const TlsResult nResult = DecryptBuffered( oPlain, oSend );
		if ( nResult == TlsResult::Closed || nResult == TlsResult::Failed )
			return nResult;
	}
	while ( nDone < nIn );

	return oPlain.size() > nPlain ? TlsResult::Ok : TlsResult::NeedMore;
}

TlsResult CTlsClient::DecryptBuffered(std::vector<BYTE>& oPlain, std::vector<BYTE>& oSend)
{
	BYTE pBuffer[ 16384 ];
	for ( ;; )
	{
		ERR_clear_error();
		const int nRead = SSL_read( m_pSsl, pBuffer, static_cast< int >( sizeof( pBuffer ) ) );
		const int nError = nRead > 0 ? SSL_ERROR_NONE : SSL_get_error( m_pSsl, nRead );
		// Replies to post-handshake messages (a KeyUpdate of our own)
		TakeOutput( oSend );
		// The data after a renegotiation request never reaches the caller.
		if ( m_bRenegotiation )
			return Fail( SEC_E_UNSUPPORTED_FUNCTION );
		if ( nRead > 0 )
		{
			oPlain.insert( oPlain.end(), pBuffer, pBuffer + nRead );
			m_nStatus = SEC_E_OK;
			continue;
		}
		switch ( nError )
		{
		case SSL_ERROR_WANT_READ:
			m_nStatus = SEC_E_INCOMPLETE_MESSAGE;
			return TlsResult::NeedMore;
		case SSL_ERROR_ZERO_RETURN:
			// close_notify. Anything after it is not part of the session.
			BIO_reset( m_pIn );
			m_nStatus = SEC_I_CONTEXT_EXPIRED;
			m_nState = State::Closed;
			return TlsResult::Closed;
		default:
			return Fail( FailureStatus( nError ) );
		}
	}
}

void CTlsClient::Shutdown(std::vector<BYTE>& oSend)
{
	if ( m_bShutdown )
		return;
	if ( m_nState != State::Established && m_nState != State::Renegotiating && m_nState != State::Closed )
		return;
	m_bShutdown = true;

	ERR_clear_error();
	const int nResult = SSL_shutdown( m_pSsl );
	if ( nResult < 0 )
	{
		BIO_reset( m_pOut );
		m_nStatus = FailureStatus( SSL_get_error( m_pSsl, nResult ) );
		return;
	}
	TakeOutput( oSend );
	m_nStatus = SEC_I_CONTEXT_EXPIRED;
}

void CTlsClient::Accept()
{
	if ( IsHandshakeComplete() )
		m_bAccepted = true;
}

bool CTlsClient::IsEstablished() const
{
	return m_nState == State::Established;
}

bool CTlsClient::IsHandshakeComplete() const
{
	return m_nState == State::Established || m_nState == State::Renegotiating || m_nState == State::Closed;
}

bool CTlsClient::IsAccepted() const { return m_bAccepted; }
TlsCred CTlsClient::Credential() const { return m_nCred; }
SECURITY_STATUS CTlsClient::LastStatus() const { return m_nStatus; }
PCCERT_CONTEXT CTlsClient::PeerCertificate() const { return m_pPeerCert; }
DWORD CTlsClient::Protocol() const { return m_nProtocol; }
ULONG CTlsClient::PostHandshakeMessages() const { return m_nPostHandshake; }

bool CTlsClient::IsTls13() const
{
	return ( m_nProtocol & SP_PROT_TLS1_3_CLIENT ) != 0 || m_nCipherProtocol == TLS1_3_VERSION;
}

TlsResult CTlsClient::Fail(SECURITY_STATUS nStatus)
{
	m_nStatus = nStatus;
	m_nState = State::Failed;
	ERR_clear_error();
	return TlsResult::Failed;
}

TlsResult CTlsClient::Establish()
{
	m_nCipherProtocol = static_cast< DWORD >( SSL_version( m_pSsl ) );
	switch ( m_nCipherProtocol )
	{
	case TLS1_VERSION:		m_nProtocol = SP_PROT_TLS1_0_CLIENT; break;
	case TLS1_1_VERSION:	m_nProtocol = SP_PROT_TLS1_1_CLIENT; break;
	case TLS1_2_VERSION:	m_nProtocol = SP_PROT_TLS1_2_CLIENT; break;
	case TLS1_3_VERSION:	m_nProtocol = SP_PROT_TLS1_3_CLIENT; break;
	default:				m_nProtocol = 0; break;
	}

	m_pPeerCert = NewCertificate( m_pSsl );
	// A manual session exists so that the owner can judge the certificate:
	// without one there is nothing to judge.
	if ( m_nCred == TlsCred::Manual && m_pPeerCert == NULL )
		return Fail( SEC_E_CERT_UNKNOWN );

	m_bAccepted = m_nCred == TlsCred::Validating;
	m_nStatus = SEC_E_OK;
	m_nState = State::Established;
	return TlsResult::Done;
}

void CTlsClient::TakeOutput(std::vector<BYTE>& oSend)
{
	TakeBio( m_pOut, oSend );
}

// The Windows status for a failed OpenSSL call. The thread's error queue
// holds the cause first and wrappers after it (a bad record MAC under
// "record layer failure"): the first error this knows decides.
SECURITY_STATUS CTlsClient::FailureStatus(int nError) const
{
	SECURITY_STATUS nStatus = SEC_E_OK;
	bool bAny = false;
	while ( const unsigned long nCode = ERR_get_error() )
	{
		bAny = true;
		if ( nStatus != SEC_E_OK || ERR_GET_LIB( nCode ) != ERR_LIB_SSL )
			continue;
		switch ( ERR_GET_REASON( nCode ) )
		{
		case SSL_R_CERTIFICATE_VERIFY_FAILED:
			nStatus = StatusFromVerifyError( SSL_get_verify_result( m_pSsl ) );
			if ( nStatus == SEC_E_OK )
				nStatus = CERT_E_MALFORMED;
			break;
		case SSL_R_UNSUPPORTED_PROTOCOL:
		case SSL_R_NO_PROTOCOLS_AVAILABLE:
		case SSL_R_TLSV1_ALERT_PROTOCOL_VERSION:
		case SSL_R_SSLV3_ALERT_HANDSHAKE_FAILURE:
		case SSL_R_NO_SHARED_CIPHER:
		case SSL_R_NO_CIPHERS_AVAILABLE:
		case SSL_R_WRONG_CIPHER_RETURNED:
			nStatus = SEC_E_ALGORITHM_MISMATCH;
			break;
		case SSL_R_DECRYPTION_FAILED_OR_BAD_RECORD_MAC:
		case SSL_R_TLSV1_ALERT_DECRYPT_ERROR:
			nStatus = SEC_E_DECRYPT_FAILURE;
			break;
		default:
			break;
		}
	}
	if ( nStatus != SEC_E_OK )
		return nStatus;
	if ( nError == SSL_ERROR_SYSCALL && ! bAny )
		return SEC_E_INTERNAL_ERROR;
	// A malformed record, an unexpected message or a fatal alert from the server
	return SEC_E_ILLEGAL_MESSAGE;
}

// Every protocol message OpenSSL handles. Counts the handshake messages that
// arrive once the handshake is complete (TLS 1.3 session tickets and key
// updates), and spots a TLS 1.2 server's HelloRequest, which DecryptBuffered
// refuses.
void CTlsClient::OnMessage(int nWrite, int nVersion, int nContentType, const void* pBuf, size_t nLen, SSL*, void* pArg)
{
	CTlsClient* pThis = static_cast< CTlsClient* >( pArg );
	if ( nWrite || nContentType != SSL3_RT_HANDSHAKE || pThis->m_nState != State::Established )
		return;
	++pThis->m_nPostHandshake;
	if ( nVersion != TLS1_3_VERSION && nLen > 0 && static_cast< const BYTE* >( pBuf )[ 0 ] == SSL3_MT_HELLO_REQUEST )
		pThis->m_bRenegotiation = true;
}
