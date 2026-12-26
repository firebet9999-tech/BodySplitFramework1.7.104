# BodySplit Framework 1.7.104 비공식 이식 준비본

이 폴더는 사용자가 제공한 BodySplit Framework 0.5.0 소스를 바탕으로 만든 **이식 준비본**입니다. 아직 게임 내 검증을 마친 배포판은 아닙니다.

## GitHub에서 빌드하기
1. 이 압축을 풀고 GitHub에서 새 빈 저장소를 만듭니다.
2. 압축을 푼 폴더의 파일을 저장소 루트에 업로드합니다. `.github/workflows/build-skyrim-1.7.104.yml`도 포함해야 합니다.
3. GitHub 저장소의 **Actions** 탭을 엽니다.
4. `Build BodySplitFramework (Skyrim 1.7.104)`를 선택하고 **Run workflow**를 누릅니다.
5. 빌드가 성공하면 실행 기록 아래 **Artifacts**에서 `BodySplitFramework-0.5.1-Skyrim-1.7.104-CI`를 내려받습니다.

## 중요한 주의사항
- Actions에서 DLL이 생성되더라도 이는 우선 컴파일 검증 결과입니다.
- 원본 `Events.cpp`의 ProcessHit 훅 오프셋 `0x4A8`은 Skyrim 1.7.104에서 검증되지 않았습니다. 원본 포팅 노트도 이 위치를 반드시 재확인하라고 명시합니다.
- 따라서 이식 검증이 끝나기 전에는 생성 DLL을 실제 세이브에 설치하지 마세요.
- 다음 단계에서 정확한 SkyrimSE.exe 1.7.104.0을 분석해 훅 위치와 vtable 슬롯을 확인해야 합니다.

## 라이선스
원작자 크레딧과 원본 모드 페이지 링크를 유지하고, 비공식 이식판임을 표시하며, 무료로 배포해야 합니다. 원본 `LICENSE.txt`와 외부 라이브러리 라이선스를 함께 보존하세요.
