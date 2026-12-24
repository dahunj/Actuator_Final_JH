///////////////////////////////////////////////////////////////////////////////
// TcpServer.cpp
//
#include "stdafx.h"
#include "TcpServer.h"

// TCP Keep-Alive 설정값 : 30초 무통신 후 5초 간격으로 확인
// (Windows Vista 이후 프로브 횟수는 10회 고정 -> 약 80초 후 끊긴 연결 감지)
#define TCP_KEEPALIVE_TIME_MS		30000
#define TCP_KEEPALIVE_INTERVAL_MS	5000

#ifdef _WINSOCK2API_
	#pragma comment(lib, "ws2_32.lib")
	#ifndef SIO_KEEPALIVE_VALS
		#define SIO_KEEPALIVE_VALS _WSAIOW(IOC_VENDOR, 4)
		struct tcp_keepalive {
			ULONG onoff;
			ULONG keepalivetime;
			ULONG keepaliveinterval;
		};
	#endif
#endif

///////////////////////////////////////////////////////////////////////////////
// CTcpClientSocket

CTcpClientSocket::CTcpClientSocket(CTcpServer* pServer)
	: m_pServer(pServer)
	, m_nReadLen(0)
	, m_nSendOffset(0)
	, m_bSendFailed(FALSE)
	, m_nLastError(0)
	, m_bBroken(FALSE)
	, m_nBrokenError(0)
	, m_nPeerPort(0)
	, m_dwConnectedAt(GetTickCount())
	, m_dwRecvBytes(0)
	, m_dwSentBytes(0)
	, m_nBusy(0)
	, m_bDeletePending(FALSE)
{
	memset(m_byRecv, 0, sizeof(m_byRecv));
}

CTcpClientSocket::~CTcpClientSocket()
{
	if (m_hSocket != INVALID_SOCKET) Close();
}

BOOL CTcpClientSocket::End_Callback()
{
	--m_nBusy;
	if (m_nBusy == 0 && m_bDeletePending) {
		delete this;
		return TRUE;
	}
	return FALSE;
}

void CTcpClientSocket::OnReceive(int nErrorCode)
{
	if (nErrorCode != 0) {
		Mark_Broken(nErrorCode, "OnReceive");
		return;
	}
	if (m_bBroken) return;

	int nRead = Receive(m_byRecv, RECV_BUFFER_SIZE);
	if (nRead == SOCKET_ERROR) {
		int nError = GetLastError();
		if (nError != WSAEWOULDBLOCK) Mark_Broken(nError, "Receive");
		return;
	}
	if (nRead <= 0) return;		
	//“0: 상대 송신 종료(EOF). 연결 정리는 FD_CLOSE의 OnClose에서 처리”

	m_dwRecvBytes += nRead;
	m_nReadLen = nRead;
	++m_nBusy;
	m_pServer->Receive_Client(this);
	End_Callback();
}

void CTcpClientSocket::OnSend(int nErrorCode)
{
	if (nErrorCode != 0) {
		Mark_Broken(nErrorCode, "OnSend");
		return;
	}
	int nPending = Get_PendingSendBytes();
	if (Flush_Send() && nPending > 0 && Get_PendingSendBytes() == 0)
		m_pServer->Log(FALSE, "Delayed send completed %s : %d bytes", (LPCTSTR)m_pServer->Describe_Client(this), nPending);
}

void CTcpClientSocket::OnClose(int nErrorCode)
{
	++m_nBusy;

	// 종료 직전에 도착한 데이터 처리
	while (!m_bDeletePending) {
		int nRead = Receive(m_byRecv, RECV_BUFFER_SIZE);
		if (nRead <= 0) break;
		m_dwRecvBytes += nRead;
		m_nReadLen = nRead;
		m_pServer->Receive_Client(this);
	}

	if (!m_bDeletePending) m_pServer->Remove_Client(this, nErrorCode);

	End_Callback();
}

int CTcpClientSocket::Get_RecvByte(BYTE* pBuffer)
{
	int nLen = m_nReadLen;
	if (nLen > 0) memcpy(pBuffer, m_byRecv, nLen);
	m_nReadLen = 0;
	return nLen;
}

BOOL CTcpClientSocket::Queue_Send(const BYTE* pData, int nLength)
{
	if (m_bSendFailed || m_bBroken || m_hSocket == INVALID_SOCKET) return FALSE;
	if (nLength <= 0) return TRUE;

	int nPending = Get_PendingSendBytes();
	if (nPending + nLength > MAX_PENDING_SEND) {
		m_nLastError = WSAENOBUFS;
		m_pServer->Log(TRUE, "Send queue full %s : pending=%d, request=%d bytes (peer not receiving)",
			(LPCTSTR)m_pServer->Describe_Client(this), nPending, nLength);
		Mark_Broken(WSAENOBUFS, "Send queue full");
		return FALSE;
	}

	// 이미 보낸 앞부분 정리
	if (m_nSendOffset > 0) {
		m_arrSend.RemoveAt(0, m_nSendOffset);
		m_nSendOffset = 0;
	}

	INT_PTR nOld = m_arrSend.GetSize();
	m_arrSend.SetSize(nOld + nLength);
	memcpy(m_arrSend.GetData() + nOld, pData, nLength);

	return Flush_Send();
}

BOOL CTcpClientSocket::Flush_Send()
{
	if (m_bSendFailed) return FALSE;

	while (m_nSendOffset < m_arrSend.GetSize()) {
		int nRemain = (int)m_arrSend.GetSize() - m_nSendOffset;
		int nSent = Send(m_arrSend.GetData() + m_nSendOffset, nRemain);
		if (nSent == SOCKET_ERROR) {
			int nError = GetLastError();
			if (nError == WSAEWOULDBLOCK) return TRUE;	// OnSend 에서 이어서 전송
			m_nLastError = nError;
			m_bSendFailed = TRUE;
			m_pServer->Log(TRUE, "Send failed %s : %s, unsent=%d bytes", (LPCTSTR)m_pServer->Describe_Client(this),
				(LPCTSTR)CTcpServer::Get_ErrorText(nError), nRemain);
			Mark_Broken(nError, "Send");
			return FALSE;
		}
		m_nSendOffset += nSent;
		m_dwSentBytes += nSent;
	}

	m_arrSend.RemoveAll();
	m_nSendOffset = 0;
	return TRUE;
}

void CTcpClientSocket::Mark_Broken(int nError, LPCTSTR pszWhere)
{
	if (m_bBroken) return;
	m_bBroken = TRUE;
	m_nBrokenError = nError;
	m_nLastError = nError;
	m_pServer->Log(TRUE, "Socket error in %s %s : %s -> connection will be closed",
		pszWhere, (LPCTSTR)m_pServer->Describe_Client(this), (LPCTSTR)CTcpServer::Get_ErrorText(nError));
}

///////////////////////////////////////////////////////////////////////////////
// CTcpServer

CTcpServer::CTcpServer()
	: m_pParent(NULL)
	, m_nPort(0)
	, m_nLastRemoveError(0)
	, m_pfnLog(NULL)
{
}

CTcpServer::~CTcpServer()
{
	Close_Socket();
}

BOOL CTcpServer::Listen_Socket(UINT nLocalPort, CWnd* pParent)
{
	Close_Socket();

	m_pParent = pParent;
	m_nPort = nLocalPort;

	if (!Create(nLocalPort, SOCK_STREAM, FD_ACCEPT)) {
		Log(TRUE, "Listen failed (create/bind) port=%u : %s", nLocalPort, (LPCTSTR)Get_ErrorText(GetLastError()));
		return FALSE;
	}
	if (!Listen(5)) {
		Log(TRUE, "Listen failed port=%u : %s", nLocalPort, (LPCTSTR)Get_ErrorText(GetLastError()));
		Close();
		return FALSE;
	}
	Log(FALSE, "Listening port=%u", nLocalPort);
	return TRUE;
}

void CTcpServer::Close_Socket()
{
	Clear_Client();
	if (m_hSocket != INVALID_SOCKET) Close();
}

void CTcpServer::OnAccept(int nErrorCode)
{
	if (nErrorCode != 0) {
		Log(TRUE, "OnAccept error port=%u : %s", m_nPort, (LPCTSTR)Get_ErrorText(nErrorCode));
		return;
	}

	CTcpClientSocket* pClient = new CTcpClientSocket(this);
	if (!Accept(*pClient)) {
		int nError = GetLastError();
		if (nError != WSAEWOULDBLOCK) Log(TRUE, "Accept failed port=%u : %s", m_nPort, (LPCTSTR)Get_ErrorText(nError));
		delete pClient;
		return;
	}
	if (!pClient->GetPeerName(pClient->m_strPeerIp, pClient->m_nPeerPort)) {
		Log(TRUE, "Accepted, but GetPeerName failed port=%u : %s", m_nPort, (LPCTSTR)Get_ErrorText(GetLastError()));
	}
	pClient->m_dwConnectedAt = GetTickCount();

	// 이벤트 등록 실패 시 수신/종료 통지를 받을 수 없으므로 연결을 받지 않음
	if (!pClient->AsyncSelect(FD_READ | FD_WRITE | FD_CLOSE)) {
		Log(TRUE, "AsyncSelect failed %s : %s -> connection rejected",
			(LPCTSTR)Describe_Client(pClient), (LPCTSTR)Get_ErrorText(GetLastError()));
		delete pClient;
		return;
	}
	Set_KeepAlive(pClient);

	int nIndex = (int)m_arrClient.Add(pClient);
	Log(FALSE, "Accepted %s, clients=%d", (LPCTSTR)Describe_Client(pClient), (int)m_arrClient.GetSize());
	Notify(UM_SERVER_ACCEPT, nIndex);
}

BOOL CTcpServer::Set_KeepAlive(CTcpClientSocket* pClient)
{
	SOCKET hSocket = pClient->m_hSocket;
	BOOL bOn = TRUE;
	if (setsockopt(hSocket, SOL_SOCKET, SO_KEEPALIVE, (const char*)&bOn, sizeof(bOn)) == SOCKET_ERROR) {
		Log(TRUE, "Keep-Alive enable failed %s : %s (dead peer detection relies on receive timeout only)",
			(LPCTSTR)Describe_Client(pClient), (LPCTSTR)Get_ErrorText(GetLastError()));
		return FALSE;
	}

#ifdef _WINSOCK2API_
	tcp_keepalive ka;
	ka.onoff = 1;
	ka.keepalivetime = TCP_KEEPALIVE_TIME_MS;
	ka.keepaliveinterval = TCP_KEEPALIVE_INTERVAL_MS;
	DWORD dwReturned = 0;
	if (WSAIoctl(hSocket, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), NULL, 0, &dwReturned, NULL, NULL) == SOCKET_ERROR) {
		Log(TRUE, "Keep-Alive interval setting failed %s : %s (system default interval is used, usually 2 hours)",
			(LPCTSTR)Describe_Client(pClient), (LPCTSTR)Get_ErrorText(GetLastError()));
		return FALSE;
	}
#endif
	return TRUE;
}

CTcpClientSocket* CTcpServer::Get_Client(int nIndex) const
{
	if (nIndex < 0 || nIndex >= m_arrClient.GetSize()) return NULL;
	return m_arrClient[nIndex];
}

int CTcpServer::Find_Client(CTcpClientSocket* pClient) const
{
	for (int i = 0; i < m_arrClient.GetSize(); i++) {
		if (m_arrClient[i] == pClient) return i;
	}
	return -1;
}

void CTcpServer::Destroy_Client(CTcpClientSocket* pClient)
{
	if (pClient->m_hSocket != INVALID_SOCKET) pClient->Close();

	if (pClient->m_nBusy > 0) pClient->m_bDeletePending = TRUE;	// 콜백 종료 후 삭제
	else delete pClient;
}

void CTcpServer::Notify(UINT nMsg, int nIndex)
{
	if (m_pParent == NULL || !::IsWindow(m_pParent->GetSafeHwnd())) {
		Log(TRUE, "Notify failed : no parent window (msg=%s, index=%d, port=%u) -> event lost",
			nMsg == UM_SERVER_ACCEPT ? "ACCEPT" : (nMsg == UM_SERVER_RECEIVE ? "RECEIVE" : "REMOVE"), nIndex, m_nPort);
		return;
	}
	m_pParent->SendMessage(nMsg, (WPARAM)nIndex, (LPARAM)m_nPort);
}

int CTcpServer::Read_Socket(int nIndex, BYTE* pBuffer)
{
	CTcpClientSocket* pClient = Get_Client(nIndex);
	if (pClient == NULL) return 0;
	return pClient->Get_RecvByte(pBuffer);
}

BOOL CTcpServer::Write_Socket(int nIndex, const BYTE* pBuffer, int nLength)
{
	CTcpClientSocket* pClient = Get_Client(nIndex);
	if (pClient == NULL) return FALSE;
	return pClient->Queue_Send(pBuffer, nLength);
}

BOOL CTcpServer::Get_ClientInfo(int nIndex, CString& strIp, UINT& nPort)
{
	CTcpClientSocket* pClient = Get_Client(nIndex);
	if (pClient == NULL) return FALSE;
	return pClient->GetPeerName(strIp, nPort);
}

int CTcpServer::Get_PendingSendBytes(int nIndex) const
{
	CTcpClientSocket* pClient = Get_Client(nIndex);
	if (pClient == NULL) return 0;
	return pClient->Get_PendingSendBytes();
}

BOOL CTcpServer::Close_Client(int nIndex)
{
	CTcpClientSocket* pClient = Get_Client(nIndex);
	if (pClient == NULL) return FALSE;

	int nPending = pClient->Get_PendingSendBytes();
	Log(nPending > 0, "Closed by local %s, unsent=%d bytes", (LPCTSTR)Describe_Client(pClient), nPending);

	m_arrClient.RemoveAt(nIndex);
	Destroy_Client(pClient);
	return TRUE;
}

int CTcpServer::Keep_OnlyClient(int nIndex)
{
	CTcpClientSocket* pKeep = Get_Client(nIndex);
	if (pKeep == NULL) return -1;

	for (int i = (int)m_arrClient.GetSize() - 1; i >= 0; i--) {
		CTcpClientSocket* pClient = m_arrClient[i];
		if (pClient == pKeep) continue;
		Log(TRUE, "Closed previous connection %s (replaced by new connection), unsent=%d bytes",
			(LPCTSTR)Describe_Client(pClient), pClient->Get_PendingSendBytes());
		m_arrClient.RemoveAt(i);
		Destroy_Client(pClient);
	}
	return Find_Client(pKeep);
}

void CTcpServer::Clear_Client()
{
	while (m_arrClient.GetSize() > 0) {
		CTcpClientSocket* pClient = m_arrClient[m_arrClient.GetSize() - 1];
		m_arrClient.RemoveAt(m_arrClient.GetSize() - 1);
		Destroy_Client(pClient);
	}
}

void CTcpServer::Check_BrokenClients()
{
	// 콜백 밖(Timer)에서 처리하여 송신 함수 도중 연결 상태가 바뀌는 재진입을 피함
	for (;;) {
		CTcpClientSocket* pBroken = NULL;
		for (int i = 0; i < m_arrClient.GetSize(); i++) {
			if (m_arrClient[i]->m_bBroken) { pBroken = m_arrClient[i]; break; }
		}
		if (pBroken == NULL) break;
		Remove_Client(pBroken, pBroken->m_nBrokenError, TRUE);	// 리스트 제거 후 UM_SERVER_REMOVE 통지
	}
}

void CTcpServer::Receive_Client(CTcpClientSocket* pClient)
{
	int nIndex = Find_Client(pClient);
	if (nIndex < 0) return;
	Notify(UM_SERVER_RECEIVE, nIndex);
}

void CTcpServer::Remove_Client(CTcpClientSocket* pClient, int nErrorCode, BOOL bLocalError)
{
	int nIndex = Find_Client(pClient);
	if (nIndex < 0) return;

	m_nLastRemoveError = nErrorCode;
	int nPending = pClient->Get_PendingSendBytes();
	if (bLocalError) {
		Log(TRUE, "Closed due to socket error %s : %s, unsent=%d bytes",
			(LPCTSTR)Describe_Client(pClient), (LPCTSTR)Get_ErrorText(nErrorCode), nPending);
	} else {
		// nErrorCode 0 : 상대방이 연결을 닫음(FIN) - 상대 프로그램 종료(정상/강제 종료 모두 해당)
		// 그 외       : RST(상대 비정상 종료), Keep-Alive/재전송 타임아웃(케이블/전원/네트워크) 등
		Log(nErrorCode != 0 || nPending > 0, "%s %s : %s, unsent=%d bytes",
			nErrorCode == WSAECONNABORTED ? "Connection aborted" : "Closed by peer",
			(LPCTSTR)Describe_Client(pClient),
			nErrorCode == 0 ? "peer closed connection (FIN: peer program exited or closed socket)" : (LPCTSTR)Get_ErrorText(nErrorCode),
			nPending);
	}

	m_arrClient.RemoveAt(nIndex);
	Destroy_Client(pClient);			// 콜백 중이므로 실제 삭제는 콜백 종료 후
	Notify(UM_SERVER_REMOVE, nIndex);	// 기존 DLL 과 동일 : 리스트에서 제거한 뒤 통지
}

///////////////////////////////////////////////////////////////////////////////
// 로그

void CTcpServer::Log(BOOL bError, LPCTSTR pszFormat, ...)
{
	if (m_pfnLog == NULL) return;

	CString strMsg;
	va_list args;
	va_start(args, pszFormat);
	strMsg.FormatV(pszFormat, args);
	va_end(args);

	m_pfnLog(bError, strMsg);
}

CString CTcpServer::Describe_Client(CTcpClientSocket* pClient) const
{
	CString str;
	str.Format("[%s:%u, index=%d, sessionSec=%lu, rx=%lu, tx=%lu]",
		(LPCTSTR)pClient->m_strPeerIp, pClient->m_nPeerPort, Find_Client(pClient),
		(GetTickCount() - pClient->m_dwConnectedAt) / 1000, pClient->m_dwRecvBytes, pClient->m_dwSentBytes);
	return str;
}

CString CTcpServer::Get_ErrorText(int nError)
{
	LPCTSTR pszName = NULL;
	switch (nError) {
	case 0:					pszName = "OK"; break;
	case WSAECONNRESET:		pszName = "WSAECONNRESET: 상대방이 연결을 강제로 끊음(RST) - 상대 프로그램 비정상 종료 등"; break;
	case WSAECONNABORTED:	pszName = "WSAECONNABORTED: 연결 중단 (Keep-Alive/재전송 타임아웃 - 케이블/전원/네트워크 끊김 등)"; break;
	case WSAETIMEDOUT:		pszName = "WSAETIMEDOUT: 응답 없음 (Keep-Alive/재전송 타임아웃)"; break;
	case WSAENETDOWN:		pszName = "WSAENETDOWN: 네트워크 다운"; break;
	case WSAENETRESET:		pszName = "WSAENETRESET: Keep-Alive 실패로 연결 끊김"; break;
	case WSAENETUNREACH:	pszName = "WSAENETUNREACH: 네트워크에 도달할 수 없음"; break;
	case WSAEHOSTUNREACH:	pszName = "WSAEHOSTUNREACH: 호스트에 도달할 수 없음"; break;
	case WSAENOTCONN:		pszName = "WSAENOTCONN: 연결되지 않음"; break;
	case WSAESHUTDOWN:		pszName = "WSAESHUTDOWN: 이미 종료된 소켓"; break;
	case WSAENOBUFS:		pszName = "WSAENOBUFS: 버퍼 부족"; break;
	case WSAEADDRINUSE:		pszName = "WSAEADDRINUSE: 포트가 이미 사용 중 (다른 프로그램/이전 인스턴스)"; break;
	case WSAEACCES:			pszName = "WSAEACCES: 포트 사용 권한 없음"; break;
	case WSAENOTSOCK:		pszName = "WSAENOTSOCK: 잘못된 소켓"; break;
	case WSANOTINITIALISED:	pszName = "WSANOTINITIALISED: 소켓 초기화 안 됨"; break;
	case WSAEWOULDBLOCK:	pszName = "WSAEWOULDBLOCK"; break;
	}

	CString str;
	if (pszName) {
		str.Format("%d(%s)", nError, pszName);
	} else {
		LPSTR pszSys = NULL;
		FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
			NULL, nError, 0, (LPSTR)&pszSys, 0, NULL);
		CString strSys = pszSys ? pszSys : "";
		if (pszSys) LocalFree(pszSys);
		strSys.TrimRight("\r\n ");
		str.Format("%d(%s)", nError, (LPCTSTR)strSys);
	}
	return str;
}
