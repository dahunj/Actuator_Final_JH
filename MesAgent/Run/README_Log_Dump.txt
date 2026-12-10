MesAgent 로그 / 덤프 안내
==========================

1. LOG\Event\YYYYMMDD.txt  (항상 기록, 중요 이벤트만)
   - [START] / [END]        : 프로그램 시작 / 정상 종료
   - [WARN] Previous run did not exit normally
                            : 이전 실행이 정상 종료되지 않음 (크래시, 작업관리자 강제 종료, 전원 차단 등)
   - [Host] / [Handler]     : 연결, 끊김(세션 시간, 끊긴 사유 오류코드), 무수신 타임아웃,
                              송신 실패, 잘못된 프레임, Listen 실패 등
   - [HostSocket]/[HandlerSocket] [ERROR] : 소켓 오류 (예: 10054 WSAECONNRESET = 상대방이 강제로 끊음)
   - [EXCEPTION]            : 메시지 처리 중 MFC 예외 (프로그램은 계속 실행)
   - [CRASH]                : 프로그램 크래시 (예외 코드, 발생 위치 모듈+오프셋, 덤프 파일 경로)
   - [HANG]                 : 화면이 60초 이상 응답 없음 (덤프 작성, 프로그램은 계속 실행)

   [연결 끊김 원인 구분 - LOG\Event 의 [HostSocket]/[HandlerSocket] 줄]
   - "Closed by peer ... peer closed connection (FIN ...)"
        : 상대 프로그램이 소켓을 닫음 (정상 종료 또는 작업관리자 강제 종료)
   - "Closed by peer ... 10054(WSAECONNRESET ...)"
        : 상대가 연결을 강제로 끊음 (상대 프로그램 비정상 종료 등)
   - "Closed by peer ... 10053(WSAECONNABORTED ...)" / "10060(WSAETIMEDOUT ...)"
        : 응답 없음 (상대 PC 전원/케이블/네트워크 끊김, Keep-Alive 약 80초 후 감지)
   - "[HostLink] Receive timeout" (70초) -> "Local link close" (140초)
        : Host 가 연결은 유지한 채 아무것도 보내지 않음
   - "Socket error in ... -> connection will be closed" -> "Closed due to socket error"
        : Agent 쪽 송신/수신 오류 (1초 이내 연결 종료 처리)
   - "Send queue full" : 상대가 데이터를 받지 않음 (4MB 초과) -> 연결 종료
   - "Listen failed ... 10048(WSAEADDRINUSE ...)" : 포트를 다른 프로그램이 사용 중
   - "Keep-Alive ... failed", "AsyncSelect failed", "Notify failed" : Agent 소켓 설정/통지 이상
   - "Closed previous connection ... (replaced by new connection)" : 같은 상대가 재접속

2. Dump\YYYYMMDD_HHMMSS_<사유>.dmp
   - 사유 : Crash, Hang, InvalidParameter, PureCall, Abort, Terminate
   - 최근 20개만 보관 (프로그램 시작 시 오래된 덤프 자동 삭제)
   - 분석 : 덤프 + 같은 빌드의 MesAgent.exe + MesAgent.pdb 를 한 폴더에 두고
            Visual Studio 에서 .dmp 파일 열기 -> "네이티브 전용으로 디버그"
            => 크래시가 난 소스 파일/줄과 호출 스택 확인
   - 주의 : 배포한 버전의 MesAgent.pdb 를 반드시 보관 (다시 빌드한 pdb 는 맞지 않음)

3. Dump\WER\  (선택, Register_WER_Dump.bat 을 관리자 권한으로 1회 실행)
   - 힙 손상 등 프로그램이 직접 잡지 못하는 크래시를 Windows 가 덤프로 남김

4. LOG\Host, LOG\Handler : 전체 송수신 내용 (항상 기록)

5. 로그 자동 삭제 : LOG\Agent, Handler, Host, Event 의 180일 지난 로그 파일
   (프로그램 시작 시 1회 + 매일 07:00). 삭제 내역은 LOG\Event 에 기록
