# SearchWin

Windows에서 PC와 가상 드라이브의 파일·폴더를 한 번에 찾는 프로그램입니다. Google Drive나 NAVER WORKS Drive를 탐색기에 연결해 두면, 어느 드라이브에 저장했는지 몰라도 이름으로 찾을 수 있습니다. **파일명과 경로**를 검색하며 문서 본문은 검색하지 않습니다.

## 다운로드

[SearchWin v1.0.0 · Windows x64](https://github.com/ryu982/searchwin/releases/tag/v1.0.0)

| 용도 | 다운로드 | 사용 방법 |
| --- | --- | --- |
| 설치형 | [SearchWin-Setup-1.0.0-x64.exe](https://github.com/ryu982/searchwin/releases/download/v1.0.0/SearchWin-Setup-1.0.0-x64.exe) | 시작 메뉴와 바탕화면 바로가기, Windows 시작 시 자동 실행, 명령줄 도구의 PATH 등록 여부를 선택합니다. |
| 무설치형 | [SearchWin.exe](https://github.com/ryu982/searchwin/releases/download/v1.0.0/SearchWin.exe) | 원하는 폴더에 저장하고 바로 실행합니다. |
| 명령줄 | [sw.exe](https://github.com/ryu982/searchwin/releases/download/v1.0.0/sw.exe) | PowerShell이나 명령 프롬프트에서 검색합니다. 설치형에도 포함됩니다. |

## 처음 사용할 때

1. SearchWin을 실행합니다. 창이 보이지 않으면 **Ctrl + Shift + F**를 눌러 시스템 트레이에 있는 검색창을 엽니다.
2. 검색창에 `계약서 ext:hwp;hwpx;pdf !초안`을 입력해 보세요. 이름에 ‘계약서’가 들어간 한글·PDF 파일 중 ‘초안’이 들어간 파일은 제외됩니다. 처음에는 파일 목록을 만드는 동안 검색 결과가 늘어납니다.
3. 결과를 선택하고 **Enter**를 누르면 파일이 열립니다. **Ctrl + Enter**를 누르면 탐색기에서 해당 파일의 위치를 확인할 수 있습니다.

폴더 이름만 기억난다면 **전체 경로**를 켜고 검색하세요. 예를 들어 `산재 ext:pdf`를 입력하면 파일명에 ‘산재’가 없어도 ‘산재’ 폴더 아래의 PDF를 찾을 수 있습니다.

## 검색 예시

| 찾으려는 항목 | 검색어 |
| --- | --- |
| 가상 드라이브에 있는 근로계약서 | `virtual: 근로계약서` |
| 로컬 드라이브에서 오늘 수정한 엑셀 파일 | `local: ext:xlsx dm:today` |
| G 드라이브에서 이름에 ‘보고서’와 ‘2026’이 모두 들어간 PDF | `G: 보고서 2026 ext:pdf` |
| 이름에 ‘위험성평가’ 또는 ‘안전점검’이 들어간 항목 | `위험성평가 \| 안전점검` |
| 이름에 ‘최종 보고서’가 띄어쓰기 그대로 들어간 파일 | `file: "최종 보고서"` |
| 이름에 ‘현장사진’이 들어간 폴더 | `folder: 현장사진` |
| 100MB보다 큰 동영상 파일 | `video: size:>100mb` |

<details>
<summary>검색 조건 더 보기</summary>

- `*`는 글자 수에 관계없이, `?`는 한 글자에 일치합니다. 예를 들어 `report_202?.xlsx`로 `report_2025.xlsx`와 `report_2026.xlsx`를 함께 찾습니다.
- `doc:`, `pic:`, `video:`, `audio:`, `zip:`, `code:`로 파일 종류를 지정합니다.
- `dm:>=2026-01-01`은 해당 날짜부터 수정한 항목을, `size:10kb..5mb`는 지정한 크기 범위의 파일을 찾습니다.
- `cloud:`는 Windows에서 오프라인 또는 필요할 때 불러오는 항목으로 표시한 결과를 찾습니다. 가상 드라이브에 있는 항목을 모두 찾을 때는 `virtual:`을 사용합니다.
- `regex:^report_.*\.pdf$`처럼 간단한 정규표현식도 사용할 수 있습니다.

</details>

## 검색 결과 활용

- 결과 목록에서 **Ctrl + C**를 누르면 파일을, **Ctrl + Shift + C**를 누르면 전체 경로를 복사합니다.
- **파일 → 검색 결과 CSV로 내보내기**를 선택하면 이름, 경로, 크기, 수정한 날짜, 드라이브 구분을 표로 저장합니다.
- 검색창에서 **Esc**를 누르면 검색어가 지워지고, 한 번 더 누르면 창이 트레이로 숨겨집니다. 프로그램을 종료하려면 **파일 → 완전히 종료**를 선택합니다.
- **Ctrl + ,**로 환경설정을 열어 호출 단축키, 시작 방식, 색인에서 제외할 폴더를 바꿀 수 있습니다. **F1**은 검색 문법과 단축키 안내를 엽니다.

## 드라이브나 파일이 보이지 않을 때

1. Windows 탐색기에서 해당 드라이브나 공유 폴더가 열리는지 확인합니다. 클라우드 서비스는 PC에 연결된 경로를 통해 검색합니다.
2. 드라이브 문자가 없는 공유 폴더는 **색인 → 가상/네트워크 폴더 경로 추가**에서 직접 선택합니다.
3. 파일을 옮기거나 드라이브를 다시 연결한 뒤에도 결과가 바뀌지 않으면 **F5**로 전체 색인을 다시 만듭니다.

## 명령줄에서 검색하기

`sw.exe`가 있는 폴더에서 PowerShell을 열고 실행합니다. 기본 출력은 최대 50개입니다.

```powershell
.\sw.exe --drives
.\sw.exe --virtual "보고서 ext:pdf"
.\sw.exe --limit 10 "계약서 ext:hwp;hwpx !초안"
```

`--reindex`는 전체 색인을 다시 만들어 저장하고, `--bench`는 색인과 검색 성능을 측정합니다.

## 동작 원리와 빌드

SearchWin은 C11과 Win32 API로 작성했습니다. 일반 권한에서는 폴더를 병렬로 읽어 색인을 만듭니다. 관리자 권한으로 실행하면 지원되는 로컬 NTFS 드라이브에서 MFT와 USN 저널을 이용해 파일 목록을 읽습니다. 가상 드라이브에서는 폴더 목록과 파일 정보를 읽습니다.

색인은 `%LOCALAPPDATA%\SearchWin\SearchWin.db`에 저장해 다음 실행 때 다시 사용합니다. 무설치형도 같은 위치에 색인을 저장합니다.

Windows에서 Visual Studio C++ Build Tools와 Windows SDK를 설치한 뒤 프로젝트 최상위 폴더에서 필요한 명령을 실행합니다.

| 명령 | 생성 파일 |
| --- | --- |
| `build.bat` | `SearchWin.exe`, `sw.exe` |
| `build_installer.bat` | 실행 파일과 설치 프로그램 `dist\SearchWin-Setup-1.0.0-x64.exe` |
