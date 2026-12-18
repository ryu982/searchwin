# SearchWin — 초경량·초고속 윈도우 파일 & 가상드라이브 검색 프로그램 (Pure C / Win32)

**SearchWin**은 Voidtools의 *Everything*처럼 가볍고 빠르게 동작하면서도, 기존 NTFS MFT 전용 검색 도구가 자동으로 잡지 못하는 **가상 드라이브(Google Drive, NAVER WORKS Drive, OneDrive, SUBST, Dokan, WinFsp, CBFS, WebDAV/네트워크 드라이브 등)**까지 완벽하게 자동 감지하고 초고속으로 검색하는 **순수 C 언어(C11) + Win32 네이티브** 프로그램입니다.

---

## 핵심 특징

1. **초경량 순수 C 네이티브 단일 실행 파일 (~294 KB)**
   - 외부 런타임(.NET, Electron, WebView, `vcruntime140.dll` 등) 의존성이 **전혀 없는** 순수 Win32 네이티브 바이너리(`SearchWin.exe`, `sw.exe`)입니다.
   - 파일 1개당 **32 바이트 고정 엔트리 + 연속 UTF-8 문자열 아레나 풀** 구조로 설계되어 수십만~백만 개 파일도 수십 MB 메모리만으로 상주합니다.

2. **가상 드라이브 자동 판별 & 하이브리드 듀얼 인덱싱 엔진**
   - **가상 볼륨 정밀 감지기 (`drives.c`)**: `IOCTL_STORAGE_QUERY_PROPERTY`, `QueryDosDeviceW`, 볼륨 플래그/디바이스 경로를 분석하여 물리 디스크(`C:`)와 가상 드라이브(`G: Google Drive`, `W: NAVER WORKS Drive`, `SUBST`, `CBFS`, `Dokan`, `WinFsp`, `SMB`)를 자동 구분하고 UI에 **`[가상]` 배지**를 표시합니다.
   - **클라우드 파일 다운로드 유발 방지**: 디렉터리 메타데이터(`FindFirstFileExW` + `FindExInfoBasic` + `FIND_FIRST_EX_LARGE_FETCH`)만 병렬로 읽어 클라우드 전용 파일이 강제로 다운로드(Hydration)되는 현상을 방지합니다.
   - **하이브리드 엔진 (`index.c`)**:
     - **관리자 권한 실행 시**: 물리 NTFS 드라이브는 **NTFS MFT / USN 저널 직접 스캔(`FSCTL_ENUM_USN_DATA`)**으로 초고속 색인하고, 가상 드라이브는 **멀티스레드 작업 훔치기(Work-Stealing) 크롤러**로 동시에 색인합니다.
     - **일반 권한 실행 시**: UAC 권한 요청 없이 모든 로컬 + 가상 드라이브를 최대 12스레드 병렬 크롤러로 고속 색인합니다.
   - **즉시 구동 캐시 (`SearchWin.db`) + 실시간 변경 감시 (`watcher.c`)**:
     - `%LOCALAPPDATA%\SearchWin\SearchWin.db` 바이너리 캐시를 통해 재실행 시 **수십 밀리초(0.02초 내외)** 만에 즉시 검색 가능하며, `ReadDirectoryChangesW` 및 `WM_DEVICECHANGE`로 파일 생성/삭제/이름 변경과 가상 드라이브 마운트를 실시간 반영합니다.

3. **멀티코어 병렬 검색 & Everything 호환 검색 문법 (`search.c`)**
   - 모든 CPU 코어를 활용해 수십만 개 파일을 **수 밀리초(1~10 ms)** 내에 실시간 필터링하며, 가상 리스트뷰(`LVS_OWNERDATA`)와 검색어 하이라이트 렌더링으로 100만 개 결과도 지연 없이 스크롤됩니다.

---

## 실행 파일 및 배포 인스톨러 구성

| 파일 | 설명 |
| :--- | :--- |
| `dist\SearchWin-Setup-1.0.0-x64.exe` | 단일 실행 배포 인스톨러 (LZMS 압축, 시작 메뉴/바탕화면/PATH/자동실행 등록 및 `Uninstall.exe` 포함, `/S` 무인 설치 지원) |
| `SearchWin.exe` | Win32 네이티브 GUI 프로그램 (가상 드라이브 필터 바, 시스템 트레이, 전역 단축키 `Ctrl+Shift+F`, 환경설정 `Ctrl+,`) |
| `sw.exe` | 터미널/파워셸용 초고속 CLI 검색 도구 (Everything의 `es.exe` 역할) |

---

## 검색 문법 안내

| 문법 | 예시 | 설명 |
| :--- | :--- | :--- |
| **공백 (AND)** | `보고서 2026 pdf` | 모든 단어가 포함된 항목 검색 |
| **`\|` (OR)** | `jpg \| png \| webp` | 하나라도 일치하는 항목 검색 |
| **`!` (NOT 제외)** | `config !temp !node_modules` | 특정 단어를 제외한 항목 검색 |
| **`"..."` (구문)** | `"최종 사업계획서"` | 공백 포함 정확한 문자열 검색 |
| **와일드카드** | `*.c`, `report_202?.xlsx` | `*`(0글자 이상), `?`(1글자) 패턴 매칭 |
| **`virtual:`** | `virtual: 계약서` | **가상 드라이브에 있는 파일/폴더만 검색** |
| **`local:`** | `local: *.dll` | 물리 로컬 디스크에 있는 항목만 검색 |
| **`cloud:`** | `cloud:` | 클라우드 오프라인(미동기화) 상태 파일 검색 |
| **드라이브 지정** | `G:` 또는 `W:\프로젝트` | 특정 드라이브 또는 하위 경로 즉시 필터링 |
| **`ext:`** | `ext:pdf;docx;xlsx;hwp` | 지정한 확장자 목록 필터링 |
| **종류 필터** | `folder:` `file:` `doc:` `pic:` `video:` `audio:` `zip:` `code:` | 파일 유형별 즉시 필터링 |
| **`size:`** | `size:>100mb`, `size:10kb..5mb`, `size:0` | 파일 크기 조건 검색 (`b`, `kb`, `mb`, `gb`, `tb`) |
| **`dm:`** | `dm:today`, `dm:week`, `dm:month`, `dm:>2026-01-01` | 수정한 날짜 조건 검색 |
| **`regex:`** | `regex:^src_.*\.(c\|h)$` | 내장 정규표현식 검색 |

---

## 주요 단축키

- **`Ctrl + Shift + F`** : 다른 프로그램 작업 중 어디서나 **SearchWin** 창 즉시 호출 / 숨기기 (환경설정에서 자유롭게 변경 가능)
- **`Ctrl + ,`** : **환경설정** 창 열기 (전역 단축키 변경, 시작 옵션, 검색 동작, 분산 인덱싱 워커/제외 폴더 설정)
- **`Enter`** : 선택한 파일 실행 또는 폴더 열기
- **`Ctrl + Enter`** : 파일이 위치한 폴더를 탐색기에서 열고 해당 파일 자동 선택
- **`Ctrl + Shift + C`** : 선택한 항목의 전체 경로 클립보드 복사
- **`Ctrl + C`** : 선택한 파일 자체를 클립보드에 복사 (탐색기/메신저에 바로 붙여넣기 가능)
- **`Alt + Enter`** : 윈도우 파일 속성 창 열기
- **`Delete`** : 휴지통으로 안전하게 삭제
- **`Ctrl + F` / `Alt + D`** : 검색어 입력창 포커스
- **`F5`** : 로컬 + 가상 드라이브 전체 재색인
- **`F1`** : 검색 문법 및 단축키 도움말 보기
- **`Esc`** : 검색어 지우기 (검색어가 비어 있으면 시스템 트레이로 숨기기)

---

## CLI 도구 (`sw.exe`) 사용 예시

```powershell
# 감지된 로컬 및 가상 드라이브 상세 확인
.\sw.exe --drives

# 즉시 검색
.\sw.exe "ext:c;h" searchwin

# 가상 드라이브(Google Drive, NAVER WORKS 등)에서만 검색
.\sw.exe --virtual 보고서

# 색인 새로고침 및 속도 벤치마크
.\sw.exe --reindex
.\sw.exe --bench
```

---

## 소스 빌드 방법 (MSVC / Visual Studio Build Tools)

Windows SDK 및 Visual Studio Build Tools(`cl.exe`, `rc.exe`)가 설치된 환경에서 아래 배치 파일 하나로 즉시 빌드됩니다.

```bat
# 실행 파일만 빌드
build.bat

# 최종 배포용 인스톨러(dist\SearchWin-Setup-1.0.0-x64.exe)까지 한 번에 빌드
build_installer.bat
```
