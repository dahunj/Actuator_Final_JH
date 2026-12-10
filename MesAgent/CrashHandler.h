///////////////////////////////////////////////////////////////////////////////
// CrashHandler.h
//
// 프로그램 비정상 종료 / 응답 없음 추적
//
// 1) 크래시 덤프 : 처리되지 않은 예외(Access Violation, Stack Overflow 등), CRT 오류
//    (Invalid Parameter, Pure Virtual Call, abort, std::terminate) 발생 시
//    <실행폴더>\Dump\YYYYMMDD_HHMMSS_<사유>.dmp 생성 + LOG\Event 에 기록
// 2) 응답 없음(Hang) 감시 : 메인 윈도우가 일정 시간 메시지를 처리하지 못하면
//    덤프를 남기고 LOG\Event 에 기록 (프로그램은 종료하지 않음)
// 3) 비정상 종료 감지 : 실행 중 표시 파일(LOG\MesAgent.running)이 다음 실행 시 남아 있으면
//    이전 실행이 정상 종료되지 않은 것으로 LOG\Event 에 기록
//    (작업관리자 강제 종료, 전원 차단, 덤프를 남기지 못한 크래시 등)
//
// 덤프 분석 : 같은 버전의 MesAgent.exe + MesAgent.pdb 를 덤프와 같은 폴더에 두고
//            Visual Studio 또는 WinDbg 로 .dmp 파일을 열면 크래시 위치(소스 줄)를 확인할 수 있음
//
#pragma once

namespace CrashHandler
{
	// 프로그램 시작 직후 1회 호출 (gsCurrentDir 설정 이후)
	void Install(LPCTSTR pszBaseDir, LPCTSTR pszVersion);

	// 정상 종료 시 호출 (실행 중 표시 파일 삭제)
	void Uninstall();

	// 응답 없음 감시 시작/종료 (메인 다이얼로그 생성 후 / 파괴 전)
	void Start_HangWatch(HWND hMainWnd, DWORD dwHangMs = 60000);
	void Stop_HangWatch();

	// 현재 상태를 덤프로 저장 (프로그램 계속 실행). 성공 시 TRUE
	BOOL Write_DumpNow(LPCTSTR pszReason);
}
