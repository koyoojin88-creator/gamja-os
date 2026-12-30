# 감자 OS

아이폰 3GS(2009)에서 도는 작은 운영체제다. 리눅스 커널을 3GS 의 칩에 맞춰 옮기고, 그 위의 화면 관리자와 앱을 새로 썼다.
첫 판 이름은 **감자 OS 1.0 프렌치 프라이**다. 판마다 감자 요리 이름을 붙인다.

만든 이야기:

- [아이폰 3GS에 감자 OS를 올린 이틀](https://koyoojin.pages.dev/posts/two-days-to-gamja-os). 첫 부팅부터 터치로 앱을 열기까지다.
- [화면을 꺼도 새던 전기를 찾아서](https://koyoojin.pages.dev/posts/screen-off-power). 화면을 끈 전류를 157mA 에서 48mA 로 줄인 과정이다.
- [아이폰 3GS를 아홉 시간 재웠다](https://koyoojin.pages.dev/posts/one-night-of-deep-sleep). 메모리만 남기고 전원을 끊어 하룻밤 재우고, 평균 약 0.7mA 를 잰 과정이다.

[English](README.en.md)

![가상머신에서 뜬 화면. 시작 화면, 타이머, 기기 상태, 전광판 둘](docs/img/screens.png)

위 그림은 가상머신에서 떴다. 전광판에 나온 값은 지어낸 것이다.

## 지금 되는 것과 안 되는 것

2026-12-26 기준이다. 개인이 취미로 만드는 초기 단계의 프로젝트이고, 평소 쓰는 폰을 대신하지 못한다.

| 기능 | 상태 |
|---|---|
| 리눅스 7.3.8 부팅, 타이머, 화면 | 된다 |
| 홈 버튼과 볼륨 버튼 조작 | 된다 |
| 전원 버튼으로 화면 끄고 켜기 | 된다. 화면 뒤의 불, 화면 회로, 터치 칩까지 끈다. 케이블을 뽑으면 USB 회로도 끄고 CPU 속도와 전압을 낮춘다(배터리에서 나가는 전류 142mA → 32mA) |
| 깊은 잠(메모리만 남기고 전원 끊기) | 화면을 끄고 케이블을 뽑으면 스스로 잠든다. 하룻밤(9시간 17분) 재워 평균 약 0.7mA 였고 버튼으로 깨어났다. 그 폰의 잠 표시를 넣어 지은 묶음에서만 켜진다([docs/sleep.md](docs/sleep.md)) |
| 통신 칩(전화·데이터) | 켜질 때 끈다. 부트로더가 켜 둔 채 넘겨줘 배터리에서 늘 46mA 를 썼다(화면을 끈 채 157mA → 112mA, 클럭과 화면 회로를 끄기 전의 값) |
| 쓰지 않는 회로의 클럭(SPI, 소리, 시리얼, NAND) | 켜질 때 끈다. 5~6mA 가 준다 |
| USB 로 컴퓨터와 연결(시리얼 셸, 파일 보내기) | 된다 |
| 홈 화면, 시계(타이머와 알람 포함. 깊은 잠에서도 울린다), 기기 상태, 전광판, 그림판, 와이파이 앱 | 된다 |
| 터치 | 된다. 손가락 하나만 쓴다. 자기 폰에서 꺼낸 터치 펌웨어가 있어야 한다([터치 펌웨어 꺼내기](#터치-펌웨어-꺼내기)) |
| 배터리 | 잔량, 전압, 전류, 온도, 충전 상태를 읽어 기기 상태 앱에 보인다 |
| 켤 때 시계 맞추기 | 된다. iOS 가 전원 칩에 남긴 값을 읽는다. 컴퓨터에서 부팅하거나 새 판을 올리는 도구를 쓰면 그때 다시 맞춘다 |
| 와이파이 | 집 공유기(WPA2)에 붙어 인터넷에서 글을 받는다. 초당 약 1.1MB 다. 폰에 공유기 열쇠를 올려 두면 저절로 붙고, 화면을 끄면 쉬고 켜면 3초 남짓 뒤에 다시 붙는다. 자기 폰에서 꺼낸 펌웨어가 있어야 한다([와이파이 펌웨어 꺼내기](#와이파이-펌웨어-꺼내기)). 웹 브라우저는 없다 |
| 소리 | 이어폰으로 시험음이 난다. 좌우와 크기 조절이 맞는다. 타이머가 끝나면 작은 종소리가 난다. 앱에서는 `app_sound("bell")` 로 부른다. 음악 앱이 맥에서 넣은 MP3 를 튼다 |
| 블루투스, 카메라, 통화 | 안 된다 |
| 리눅스가 켜진 동안의 충전 | 컴퓨터에 꽂으면 된다(USB 한도 450mA, 92% 에서 배터리로 +267mA). 벽 충전기는 데이터 선 전압으로 가려 450mA 까지 올린다. 둘로 시험해 하나는 충전됐고, 하나는 힘에 부쳐 100mA 로 떨어져 충전되지 않았다 |

폰의 저장장치에는 아무것도 쓰지 않는다. 메모리에만 올라가므로 전원을 껐다 켜면 원래 iOS 로 돌아가고, 켤 때마다 컴퓨터와 케이블이 필요하다. 저장 칩에 든 감자 OS 로 켜는 실험([docs/nand-boot.md](docs/nand-boot.md))만 예외로, 켜진 iOS 가 자기 시스템 영역에 파일 둘을 쓴다.

2026-12-14 에 3GS 에서 켜고 손가락으로 앱을 썼다. 터치 펌웨어를 넣은 부팅 파일로도 켰고, 커널이 뜬 지 1.7초 만에 터치가 켜졌다.

<img src="docs/img/first-boot.jpg" width="260" alt="아이폰 3GS 화면에 뜬 리눅스 부팅 글자와 펭귄">

2026-12-13 두 번째 부팅 때 3GS 화면을 찍은 사진이다. 반사와 얼룩은 지웠다.

## 구조

```
앱(home, clock, status, board 들) 앱마다 따로 도는 프로그램. 그림판에 그리고 바뀐 줄을 알린다
화면 관리자(os/wm.c)               앱을 띄우고, 버튼과 손가락을 나눠 주고, 앞에 있는 앱을 화면에 낸다
와이파이(wifi/wifi.c)              칩을 직접 다루고 wlan0 을 만든다. 화면 관리자가 띄우고 끝낸다
소리(sound/sound.c)                소리를 낼 때만 떠서 회로를 켜고, 다 내면 끄고 끝난다
리눅스 7.3.8 + 3GS 지원(port/)     타이머와 USB PHY 드라이버, dwc2 설정, 장치 트리
로더(port/loader/shim.S)           캐시를 비우고 MMU 를 끈 뒤 커널로 넘긴다
패치된 iBSS                        Trognon 과 ipwndfu 가 메모리에서 띄운다
```

- 앱이 죽어도 화면 관리자는 살아남는다. "앱이 멈췄어요"를 띄우고 홈으로 돌아간다.
- 처음에 커널의 네트워크를 꺼 두고 만들어, 소켓 없이 화면 관리자가 앱에 메모리 그림판과 파이프 둘을 파일 번호로 물려준다.
- 앱 넷과 화면 관리자를 합쳐 메모리를 약 9MB 쓰고, 쉴 때 CPU 는 0% 였다(2026-12-13 3GS 에서 잰 값).

하드웨어에서 알아낸 것은 [docs/hardware.md](docs/hardware.md)에, 잠들고 깨어나는 설계는 [docs/sleep.md](docs/sleep.md)에, 와이파이 프로그램의 설계와 시험은 [docs/wifi.md](docs/wifi.md)에, 소리 프로그램은 [docs/sound.md](docs/sound.md)에, 저장 칩에서 켜는 방법과 남은 일은 [docs/nand-boot.md](docs/nand-boot.md)에 있다, 맥 없이 켜는 길(NOR) 조사는 [docs/untether.md](docs/untether.md)에 있다.

## 빌드

화면 자산은 파이썬 Pillow 로, 나머지는 리눅스에서 짓는다. 맥에서는 우분투 26.04 arm64 가상머신(Lima)을 썼다.

```sh
sudo apt install build-essential gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf \
  bc bison flex libssl-dev libelf-dev cpio python3 device-tree-compiler xz-utils git rsync kmod
```

1. [리눅스 7.3.8](https://kernel.org)과 [busybox 1.38.0](https://busybox.net) 소스를 `~/src` 에 푼다. 커널 소스 폴더에서는 `git init && git add -A && git commit -m base` 를 한 번 한다. 바뀐 것을 패치로 남기는 데 쓴다.
2. 차례로 짓는다.

```sh
python3 os/mkassets.py out/os/assets   # 글자 그림, 아이콘, 로고
bash os/build.sh "$PWD/out/os"         # 화면 관리자와 앱
bash os/test/run.sh "$PWD/out/os"      # 폰 없이 화면을 떠 본다(선택, sudo 필요). 결과는 out/os/test/shots/
bash port/build.sh                     # 커널, 장치 트리, 로더 → out/3gs-linux.bin
```

## 터치 펌웨어 꺼내기

터치 칩은 켤 때마다 펌웨어를 넣어 줘야 하는데, 애플 것이라 이 저장소에 없다. 자기 폰의 iOS 에서 꺼낸다. 건너뛰어도 되고, 그러면 버튼으로만 쓴다.

폰이 탈옥돼 있고 OpenSSH 와 ldid(Cydia 의 Link Identity Editor)가 있어야 한다. 맥에는 Xcode 와 iproxy([libusbmuxd](https://github.com/libimobiledevice/libusbmuxd))가 있어야 한다.

```sh
sh touch/fetch_ios.sh                  # 폰을 iOS 로 켜서 USB 로 꽂아 둔다 → dl/ios-mt/
```

iOS 6.1.6 인 3GS 한 대에서 해 봤다(2026-12-14).

그 뒤에 위의 `os/build.sh` 와 `port/build.sh` 를 다시 돌리면 부팅 파일에 들어간다. 이렇게 지은 파일에는 애플 펌웨어가 들어 있으니 남에게 나눠 주지 않는다.

## 와이파이 펌웨어 꺼내기

와이파이 칩의 펌웨어와 그 폰의 설정값도 이 저장소에 없다. 터치 펌웨어와 같은 준비를 하고 자기 폰의 iOS 에서 꺼낸다. 건너뛰면 와이파이만 안 된다.

```sh
sh wifi/fetch_ios.sh                   # 폰을 iOS 로 켜 둔다 → dl/ios-wifi/
```

그 뒤에 `os/build.sh` 와 `port/build.sh` 를 다시 돌린다. 공유기 비밀번호는 폰에 두지 않는다. 컴퓨터에서 열쇠로 바꿔 켤 때마다 USB 로 올린다.

```sh
python3 -I wifi/key.py                 # 이름과 비밀번호를 묻는다 → out/wifi/key.bin
sh wifi/send_key.sh                    # 켜져 있는 폰에 올린다. 지울 때는 off 를 붙인다
```

## 3GS 에서 켜기

⚠️ 자기 폰에서만, 잃어도 되는 폰으로 한다. 결과를 보증하지 않는다.

1. [Trognon](https://github.com/SebE585/trognon)을 `ref/trognon` 에, 그 안내대로 패치한 [ipwndfu](https://github.com/axi0mX/ipwndfu)를 `tools/ipwndfu` 에 둔다. 다른 자리면 `TROGNON`, `IPWNDFU`, `TROGNON_LIBUSB_PATH` 로 알려 준다.
2. ipwndfu 가 요구하는 iBSS 파일은 애플 것이라 이 저장소에 없다. ipwndfu 의 안내대로 iOS 4.3.5 복원 파일에서 직접 꺼낸다.
3. 폰을 DFU 로 두고 `port/boot/boot.sh` 를 돌린다. 익스플로잇은 한 번에 안 될 때가 있으니, 실패하면 DFU 부터 다시 한다.
4. 홈 화면이 뜨면 아이콘을 눌러 연다. 터치 펌웨어를 넣지 않았으면 볼륨 버튼으로 고르고 홈 버튼으로 연다.

맥에서는 USB 로 명령을 보낼 수 있다. 화면 관리자와 앱을 고치면 커널을 다시 올리지 않고 `os/deploy.sh` 로 10초쯤에 바꿔 넣는다.
커널까지 새로 지었으면 `os/kexec.sh` 로 DFU 없이 갈아탄다. 13~15초 걸린다. 전원을 끄면 iOS 로 돌아가는 것은 같다.

```sh
python3 -I port/boot/sh3gs.py 'uname -a'
sh os/apps/board/board-demo.sh > out/board.txt && python3 -I port/boot/sh3gs.py --push out/board.txt /tmp/board.txt
```

전광판은 와이파이로도 값을 받는다. 폰의 `/tmp/board.url` 에 `http://` 주소를 한 줄 넣어 두면, 전광판이 앞에 떠 있고 와이파이가 이어진 동안 1분마다 같은 형식의 글을 받아 온다. 글의 첫 줄은 `TIME` 과 지금 시각(초)이어야 하고, 폰 시계도 그것에 맞춘다. 값을 주는 서버는 이 저장소에 없다. 암호화하지 않으니 집 안에서만 쓴다.

## 앱 만들기

`os/apps/<이름>/` 에 `app.c` 와 화면에 나올 이름을 적은 `name` 을 둔다. `os/build.sh` 가 폴더를 찾아 짓는다.

```c
#include "../../ui.h"

static int n;
static void key(int k) { if (k == KEY_NEXT) n++; }
static void tap(int x, int y) { n++; }
static void draw(Surf *s)
{
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	for (int i = 0; i < n; i++)
		ui_rrect(s, 24 + i % 5 * 56, 40 + i / 5 * 56, 48, 48, 12, C_POTATO);
	ui_text_c(s, s->w / 2, 420, F_M, C_TEXT, "누르면 감자를 심어요");
}
int main(void) { return app_run(&(App){ .interval = 1000, .draw = draw, .key = key, .tap = tap }); }
```

그리기 함수는 [os/ui.h](os/ui.h)에 있다. 아이콘은 `os/mkassets.py` 에서 그린다. 없으면 빈 칸으로 나온다.

## 빚진 곳

- [Trognon](https://github.com/SebE585/trognon): 3GS 에서 패치된 iBSS 를 띄우는 길, 버튼 핀, 기기에서 읽은 레지스터 값
- [openiBoot](https://github.com/iDroid-Project/openiBoot): S5L8920 의 주소와 레지스터, 아이폰 3G 터치 칩과 대화하는 절차
- [ipwndfu](https://github.com/axi0mX/ipwndfu): limera1n
- [Pretendard](https://github.com/orioncactus/pretendard): 화면 글꼴
- [minimp3](https://github.com/lieff/minimp3): MP3 풀기
- 리눅스, busybox

코드와 문서는 Claude(Anthropic)와 함께 썼다.

## 라이선스

커널 쪽은 GPL-2.0-only, 시스템과 앱은 GPL-3.0-or-later, 글꼴은 OFL-1.1, MP3 를 푸는 minimp3 는 CC0 이다. 자세한 것은 [LICENSE](LICENSE)에 있다.

애플과 관계없는 개인 프로젝트다. iPhone 은 Apple Inc. 의 상표이고, 여기서는 되는 기기를 가리키는 데만 쓴다. 애플의 펌웨어, 글꼴, 소프트웨어는 이 저장소에 없다.

© 2026 고유진
