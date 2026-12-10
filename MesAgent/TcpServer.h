///////////////////////////////////////////////////////////////////////////////
// TcpServer.h
//
// CSServerSocket DLL(CServerSocketCS) 대체 클래스.
// - 인터페이스와 통지 메시지(UM_SERVER_*)는 기존 DLL 과 동일하게 유지
//   * 클라이언트는 리스트 위치(Index)로 구분
//   * 연결 종료 시 리스트에서 먼저 제거한 뒤 UM_SERVER_REMOVE(제거된 Index) 통지
//   * 통지는 SendMessage(동기) 로 전달
// - 변경점
//   * Write_Socket : 부분 송신/WSAEWOULDBLOCK 시 나머지를 큐에 보관하고 OnSend 에서 재전송
//                   (기존 DLL 은 남은 데이터를 버리고 TRUE 를 반환했음)
//   * 연결 종료 직전 소켓에 남아 있는 수신 데이터를 모두 읽어서 통지
//   * TCP Keep-Alive 설정 (Half-open 연결 감지)
//   * Close_Client / Keep_OnlyClient 로 특정 클라이언트를 닫을 수 있음
//   * Listen 실패 시 소켓을 닫아서 재시도 가능
//   * Set_Logger 로 소켓 오류(연결 끊김 사유, 송신 실패, Listen/Accept 실패 등) 로그 출력
//   * 수신/송신 오류가 난 연결은 '오류' 표시 후 Check_BrokenClients()(1초 Timer)에서
//     연결 종료 처리 + UM_SERVER_REMOVE 통지 (끊긴 소켓이 연결 상태로 남지 않도록)
//
#pragma once

#include <afxsock.h>		// MFC socket extensions
#include <afxtempl.h>

#define UM_SERVER_ACCEPT	WM_USER+9008
#define UM_SERVER_RECEIVE	WM_USER+9009
#define UM_SERVER_REMOVE	WM_USER+9010

class CTcpServer;

// 소켓 로그 콜백 : bError = TRUE 이면 오류
typedef void (*PFN_TCP_LOG)(BOOL bError, LPCTSTR pszMessage);

///////////////////////////////////////////////////////////////////////////////
class CTcpClientSocket : public CAsyncSocket
{
	friend class CTcpServer;

public:
	enum { RECV_BUFFER_SIZE = 1024 };				// Read_Socket 버퍼는 최소 RECV_BUFFER_SIZE 바이트
	enum { MAX_PENDING_SEND = 4 * 1024 * 1024 };	// 송신 대기 최대 크기

	explicit CTcpClientSocket(CTcpServer* pServer);
	virtual ~CTcpClientSocket();

	virtual void OnReceive(int nErrorCode);
	virtual void OnSend(int nErrorCode);
	virtual void OnClose(int nErrorCode);

	int  Get_RecvByte(BYTE* pBuffer);
	BOOL Queue_Send(const BYTE* pData, int nLength);
	int  Get_PendingSendBytes() const { return (int)m_arrSend.GetSize() - m_nSendOffset; }
	int  Get_LastSocketError() const { return m_nLastError; }
	BOOL Is_Broken() const { return m_bBroken; }

private:
	BOOL Flush_Send();
	void Mark_Broken(int nError, LPCTSTR pszWhere);
	BOOL End_Callback();	// TRUE 이면 객체가 삭제되었으므로 더 이상 this 사용 금지

	CTcpServer*	m_pServer;
	BYTE		m_byRecv[RECV_BUFFER_SIZE];
	int			m_nReadLen;

	CByteArray	m_arrSend;
	int			m_nSendOffset;
	BOOL		m_bSendFailed;
	int			m_nLastError;
	BOOL		m_bBroken;			// 소켓 오류 발생 -> Check_BrokenClients 에서 종료 처리
	int			m_nBrokenError;

	CString		m_strPeerIp;		// 접속 시점의 상대방 주소 (종료 후에도 로그에 사용)
	UINT		m_nPeerPort;
	DWORD		m_dwConnectedAt;
	DWORD		m_dwRecvBytes;
	DWORD		m_dwSentBytes;

	int			m_nBusy;			// 콜백 처리 중 (중첩 깊이)
	BOOL		m_bDeletePending;	// 콜백 처리 중에 닫기 요청됨 -> 콜백 종료 후 삭제
};

///////////////////////////////////////////////////////////////////////////////
class CTcpServer : public CAsyncSocket
{
	friend class CTcpClientSocket;

public:
	CTcpServer();
	virtual ~CTcpServer();
	virtual void OnAccept(int nErrorCode);

	BOOL Listen_Socket(UINT nLocalPort, CWnd* pParent = NULL);
	void Close_Socket();

	int  Read_Socket(int nIndex, BYTE* pBuffer);	// pBuffer 크기 >= RECV_BUFFER_SIZE
	BOOL Write_Socket(int nIndex, const BYTE* pBuffer, int nLength);

	BOOL Get_ClientInfo(int nIndex, CString& strIp, UINT& nPort);
	int  Get_ClientCount() const { return (int)m_arrClient.GetSize(); }
	int  Get_PendingSendBytes(int nIndex) const;
	int  Get_LastRemoveError() const { return m_nLastRemoveError; }

	// 통지(UM_SERVER_REMOVE) 없이 해당 클라이언트를 닫음
	BOOL Close_Client(int nIndex);
	// nIndex 를 제외한 모든 클라이언트를 통지 없이 닫음. 남긴 클라이언트의 새 Index(0) 반환, 실패 시 -1
	int  Keep_OnlyClient(int nIndex);
	void Clear_Client();

	// 오류 표시된 연결을 종료하고 UM_SERVER_REMOVE 통지 (1초 주기 Timer 에서 호출)
	void Check_BrokenClients();

	void Set_Logger(PFN_TCP_LOG pfnLog) { m_pfnLog = pfnLog; }
	static CString Get_ErrorText(int nError);	// "10054(WSAECONNRESET: ...)"

private:
	void Log(BOOL bError, LPCTSTR pszFormat, ...);
	CString Describe_Client(CTcpClientSocket* pClient) const;
	CTcpClientSocket* Get_Client(int nIndex) const;
	int  Find_Client(CTcpClientSocket* pClient) const;
	void Destroy_Client(CTcpClientSocket* pClient);
	void Notify(UINT nMsg, int nIndex);

	void Receive_Client(CTcpClientSocket* pClient);
	void Remove_Client(CTcpClientSocket* pClient, int nErrorCode, BOOL bLocalError = FALSE);

	BOOL Set_KeepAlive(CTcpClientSocket* pClient);

	CWnd*	m_pParent;
	UINT	m_nPort;
	int		m_nLastRemoveError;
	PFN_TCP_LOG m_pfnLog;
	CArray<CTcpClientSocket*, CTcpClientSocket*> m_arrClient;
};
