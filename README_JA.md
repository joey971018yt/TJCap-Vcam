<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap" />
</p>

<h1 align="center">TJCap</h1>

<p align="center">
  <a href="README.md">繁體中文</a> ｜ <a href="README_EN.md">English</a> ｜ <b>日本語</b> ｜ <a href="https://joey971018yt.github.io/TJCap-Vcam/ja/">公式サイト（日本語）</a>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-Vcam?color=2563eb&label=Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-Vcam/total?color=10b981&label=Downloads&logo=windows" alt="Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20" />
  <img src="https://img.shields.io/badge/Rust-Core%20(0%20deps)-DEA584?logo=rust" alt="Rust Core (0 external deps)" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  Windows 10 / 11 専用の iOS・Android 両対応・有線 USB 仮想キャプチャーカード。<br/>
  USB-C または Lightning ケーブル1本で、最大 3840p・60/120fps（黒帯なしのネイティブ比率）と 48kHz ステレオ音声を OBS・Discord・Zoom へ直接出力します。<br/>
  <sub>キャプチャーボード不要 · iPhone / iPad / Android を1アプリで対応 · iTunes 不要 · 脱獄/Root 不要 · 100% ローカル処理</sub>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><b>⬇ 無料ダウンロード v3.2.0</b></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/joey971018yt/TJCap-Vcam"><b>⭐ GitHub で Star</b></a>
  &nbsp;·&nbsp;
  <a href="https://joey971018yt.github.io/TJCap-Vcam/ja/">🌐 日本語ガイド</a>
  &nbsp;·&nbsp;
  <a href="https://twitter.com/intent/tweet?text=%E3%82%AD%E3%83%A3%E3%83%97%E3%83%81%E3%83%A3%E3%83%BC%E3%83%9C%E3%83%BC%E3%83%89%E4%B8%8D%E8%A6%81%EF%BC%81iPhone%E3%83%BBiPad%E3%83%BBAndroid%20%E3%82%92%20USB%201%E6%9C%AC%E3%81%A7%20OBS%20%E3%81%B8%E6%9C%89%E7%B7%9A%E9%85%8D%E4%BF%A1%E3%81%A7%E3%81%8D%E3%82%8B%E7%84%A1%E6%96%99%E3%82%AA%E3%83%BC%E3%83%97%E3%83%B3%E3%82%BD%E3%83%BC%E3%82%B9%E3%80%8CTJCap%E3%80%8D&url=https%3A%2F%2Fjoey971018yt.github.io%2FTJCap-Vcam%2Fja%2F">📣 X でシェア</a>
</p>

---

## なぜ TJCap なのか？（キャプチャーボード不要・iOS 版 scrcpy）

`scrcpy` は Android 画面ミラーリングの定番ですが iPhone・iPad には非対応で、OBS ではウィンドウキャプチャが必要になります。一方、HDMI キャプチャーボードと変換アダプターは高額になりがちです。**TJCap** は 1 つの無料オープンソースアプリで iOS と Android の両方を DirectShow 仮想デバイスとして提供します。

| 項目 | TJCap (v3.2.0) | HDMI キャプチャーボード + アダプター | 無線ミラーリングソフト | scrcpy |
| :--- | :--- | :--- | :--- | :--- |
| 価格・ライセンス | **完全無料（Apache-2.0）** | 数千円〜2万円超 | 有料 / 透かしあり多数 | 無料（Apache-2.0） |
| iOS（iPhone / iPad） | **対応（iTunes 不要）** | 対応（要変換アダプター） | アプリによる | 非対応（Android のみ） |
| Android | **対応（最大 120fps + AudioGuard）** | 要 DP Alt Mode | 対応（Wi-Fi 遅延あり） | 対応 |
| OBS 仮想デバイス | **DirectShow 映像 + 48kHz 音声** | UVC / HDMI | ウィンドウキャプチャのみ | ウィンドウキャプチャのみ |
| 解像度・比率 | **最大 3840p ネイティブ（黒帯なし）** | 16:9 固定が多い | 1080p 上限が多い | ネイティブ比率 |
| 接続とプライバシー | **USB 有線 · 100% ローカル処理** | HDMI 有線 · ローカル | Wi-Fi · 音ズレあり | USB / TCP · ローカル |

---

## 主な機能

- **iOS・Android 統合＆仮想デバイス共通化**：`TJCap (Video)` と `TJCap (Audio)`（48kHz ステレオ）を DirectShow として登録。既存の COM `CLSID` を維持しているため、OBS シーンを作り直す必要がありません。
- **iOS 有線直結（iTunes 不要）**：Apple QuickTime / Valeria (`SubClass 0x2A`) と Windows CNG (`BCrypt`) による独自 `usbmux` / `lockdownd` ペアリングを実装。iTunes 導入済み環境とも共存可能です。
- **Android 直接キャプチャ + `AudioGuard`**：ADB と `scrcpy-server v5.0.1` を同梱（スマホ側アプリ不要・最大 120fps）。Android 13+ ではゲーム内ボイスチャット時に音がスマホスピーカーへ戻るのを防ぐ `AudioGuard` を搭載（Root 不要）。USB デバッグ不可時の AOA + Companion APK モードも同梱しています。
- **ネイティブ比率＆メモリ安全な Rust コア**：iPad の 4:3 や縦画面スマホも黒帯なしで出力。`D3D11VA` ハードウェアデコード（TDR 時は自動で CPU フォールバック）に加え、プロトコル解析・SSE2 BT.709 色変換・リングバッファ統計を依存ゼロの `rust/tjcap_core` に移行済みです。
- **モニタリング＆診断機能**：枠なし全画面モニター（`F11`）、RivaTuner 風フレーム時間グラフ HUD（`Tab`、`G` でコンパクト表示）、原寸 PNG スクリーンショット（`F12`）、12 段階 X-Ray 診断レポート（個人情報自動マスク）を備えています。

---

## ダウンロードとインストール

[GitHub Releases](https://github.com/joey971018yt/TJCap-Vcam/releases/latest) から Windows x64 版をダウンロードできます：

1. **インストーラー版（推奨）**：[`TJCap-Setup-v3.2.0.exe`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Setup-v3.2.0.exe)（6.8 MB）
2. **ポータブル版 ZIP**：[`TJCap-Portable-v3.2.0.zip`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Portable-v3.2.0.zip)（7.3 MB）
3. **Android AOA 予備 APK**：[`TJCap-Companion-v1.0.0.apk`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Companion-v1.0.0.apk)（129 KB）

### Windows SmartScreen と SHA-256 検証

無料コミュニティ版のため商用のコード署名証明書は未取得です。初回起動時の SmartScreen 警告では、PowerShell で SHA-256 を確認したうえで「詳細情報 → 実行」を選択してください：

```powershell
Get-FileHash .\TJCap-Setup-v3.2.0.exe -Algorithm SHA256
```

| ファイル名（v3.2.0） | 公式 SHA-256 |
| :--- | :--- |
| `TJCap-Setup-v3.2.0.exe` | `3fe48ce2dca238c1359107e9aaecef7316123e981b9f6c6fb95e0b20d6893e71` |
| `TJCap-Portable-v3.2.0.zip` | `6f6dd27cb884e11c789ccce81f778e93e8540d7f2f752fc8039a5f5ecf8c1cb1` |
| `TJCap-Companion-v1.0.0.apk` | `bc9049949a5c3432c8ea5f5dfda93049ddaa956e354cad5ed05e137f25c2c72d` |

---

## クイックスタート（OBS Studio）

1. `TJCap` を起動し、上部の **Device Mode** で `iOS (iPhone / iPad)` または `Android` を選択します。
2. **USB ケーブルで接続**：
   - **iOS**：ロック解除して接続し、端末で「信頼」をタップします。
   - **Android（推奨）**：「開発者向けオプション → USB デバッグ」を有効にして許可します（アプリ不要）。
3. 解像度上限を確認し、**Start Capture**（キャプチャ開始）をクリックします。
4. **OBS Studio** で「映像キャプチャデバイス」→ `TJCap (Video)` を追加し、「カスタム音声デバイスを使用する」→ `TJCap (Audio)` を選択します。

---

## USB 速度と解像度上限

| 検出速度 | 選択できる上限 | 備考 |
| :--- | :--- | :--- |
| USB 3.x (`5 / 10 / 20 Gbps`) | `3840p` | 最新スマホ・iPad のネイティブ解像度に対応 |
| USB 2.0 (`480 Mbps`) | `2560p (2K)` | Lightning・USB-C 2.0 ケーブル（長時間配信は `1920p` 推奨） |
| USB 1.1 (`12 Mbps`) | `1280p (720p)` | 低速ハブ保護上限 |

---

## ソースからのビルド (Windows x64 MSVC)

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release --parallel
.\build-msvc\Release\ios_vcam_tests.exe
```

---

## ライセンス

[Apache License 2.0](LICENSE) のもとで公開しています。同梱のサードパーティコンポーネント（`adb`、`scrcpy-server`、`libusb-1.0.dll`、署名済み `libusb0.sys`）については [NOTICE](NOTICE) および [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) をご覧ください。

---

<p align="center">
  キャプチャーボード代の節約に役立ったら、ぜひ <b>⭐ Star</b> や X でのシェアで応援してください！<br/>
  <a href="https://github.com/joey971018yt/TJCap-Vcam">GitHub リポジトリ</a> ·
  <a href="https://joey971018yt.github.io/TJCap-Vcam/ja/">日本語ガイド</a> ·
  <a href="https://github.com/joey971018yt/TJCap-Vcam/issues">Issue 報告</a>
</p>
