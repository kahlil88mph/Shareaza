//
// TlsLinux.cpp (Linux engine host): the TLS session and certificate checks.
//
// On Windows CTlsClient runs a TLS session over Schannel (TlsClient.cpp) and
// TlsVerify.cpp evaluates server certificates with wincrypt. Linux has no
// TLS implementation yet (an OpenSSL port is a later milestone), so every
// session fails to start with SEC_E_UNSUPPORTED_FUNCTION and there are never
// certificates to check. The callers already handle a failed session: an
// HTTPS source is dropped with a TLS error in the log, and other sources
// carry on. The certificate policy, the trust store and the host-name rules
// in TlsVerify.cpp and TlsPolicy.cpp are shared with Windows.
//
// This file is part of the Linux port of SHAREAZA and is GPL v2 or later.
//

#include "TlsClient.h"
#include "TlsVerify.h"

PCCERT_CONTEXT CertDuplicateCertificateContext(PCCERT_CONTEXT pCert)
{
	return pCert;
}

BOOL CertFreeCertificateContext(PCCERT_CONTEXT)
{
	return TRUE;
}

TlsCertProblem VerifyServerCertificate(PCCERT_CONTEXT pCert, const std::wstring& sHost)
{
	(void)pCert;
	(void)sHost;
	return TlsCertProblem::Unverifiable;
}

std::wstring CertFingerprintSha256(PCCERT_CONTEXT)
{
	return std::wstring();
}

bool CTlsClient::Startup()
{
	return false;	// "TLS credentials failed" at startup, as when Schannel has none
}

void CTlsClient::Cleanup()
{
}

CTlsClient::CTlsClient(TlsCred nCred, const std::wstring& sHost)
	: m_nCred			( nCred )
	, m_sHost			( sHost )
	, m_nState			( State::Initial )
	, m_nStatus			( SEC_E_OK )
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
}

TlsResult CTlsClient::Fail(SECURITY_STATUS nStatus)
{
	m_nStatus = nStatus;
	m_nState = State::Failed;
	return TlsResult::Failed;
}

TlsResult CTlsClient::Establish()
{
	return Fail( SEC_E_UNSUPPORTED_FUNCTION );
}

TlsResult CTlsClient::Start(std::vector<BYTE>& oSend)
{
	oSend.clear();
	return Fail( SEC_E_UNSUPPORTED_FUNCTION );
}

TlsResult CTlsClient::Handshake(const BYTE*, size_t, std::vector<BYTE>& oSend)
{
	oSend.clear();
	return Fail( m_nState == State::Failed ? m_nStatus : SEC_E_UNSUPPORTED_FUNCTION );
}

void CTlsClient::Accept()
{
	m_bAccepted = true;
}

TlsResult CTlsClient::Encrypt(const BYTE*, size_t, std::vector<BYTE>& oSend)
{
	oSend.clear();
	return Fail( m_nState == State::Failed ? m_nStatus : SEC_E_UNSUPPORTED_FUNCTION );
}

TlsResult CTlsClient::Decrypt(const BYTE*, size_t, std::vector<BYTE>& oPlain, std::vector<BYTE>& oSend)
{
	oPlain.clear();
	oSend.clear();
	return Fail( m_nState == State::Failed ? m_nStatus : SEC_E_UNSUPPORTED_FUNCTION );
}

void CTlsClient::Shutdown(std::vector<BYTE>& oSend)
{
	oSend.clear();
	m_bShutdown = true;
}

bool CTlsClient::IsEstablished() const { return false; }
bool CTlsClient::IsHandshakeComplete() const { return false; }
bool CTlsClient::IsAccepted() const { return m_bAccepted; }
TlsCred CTlsClient::Credential() const { return m_nCred; }
SECURITY_STATUS CTlsClient::LastStatus() const { return m_nStatus; }
PCCERT_CONTEXT CTlsClient::PeerCertificate() const { return m_pPeerCert; }
DWORD CTlsClient::Protocol() const { return m_nProtocol; }
bool CTlsClient::IsTls13() const { return false; }
ULONG CTlsClient::PostHandshakeMessages() const { return m_nPostHandshake; }
