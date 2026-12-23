<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="brand/hoshikuzu_stacked_cream.svg">
  <img src="brand/hoshikuzu_stacked_ink.svg" width="300" alt="星屑灯 HOSHIKUZU-TŌ">
</picture>

<br>

<h3>銀河を旅する星屑が灯す、明かり</h3>

<br>

[紹介動画](https://youtu.be/LIFDgEcAJlk)　·　[Web モニター](https://monoradio102.github.io/stardust-lamp/)　·　[回路と基板](hardware/)　·　[ファーム](firmware/stardust/)


<a href="https://youtu.be/LIFDgEcAJlk"><img src="images/hero.jpg" width="820" alt="宇宙線が通ると、光る。暗い部屋で青く光った星屑灯（クリックで紹介動画へ）"></a>

<br><br>


<p>
星がその一生を終えるとき、超新星爆発が起こります。<br>
その衝撃波で光の速さ近くまで加速された粒子は、<br>
銀河の磁場に導かれて、一千万年もの旅を続けます。
</p>

<p>✦</p>

<p>
地球の大気には、その粒子の雨が降り注いでいます。<br>
上空 15 km で空気の原子核とぶつかり、<br>
粒子は大気に溶けていきます。<br>
そのとき生まれるのが、<br>
ミューオンという小さな粒子です。<br>
ミューオンは今も、あなたの手のひらを<br>
毎秒ひとつずつ通り抜けています。
</p>

<p>✦</p>

<p>
このランプは、そのミューオンがガイガー管に残す<br>
かすかな痕跡を増幅して、<br>
1 分に 2 回ほど、ふわりと灯ります。<br>
銀河を巡った旅の、最後のしるしです。
</p>

<br><br>

<img src="images/lamp_bright.jpg" width="49%" alt="明るい部屋の星屑灯。台の中に 2 本のガイガー管が見える">
<img src="images/lamp_glow.jpg" width="49%" alt="暗い部屋で、宇宙線が通った瞬間に光る結晶">

<br><br>

<img src="hardware/images/pcb_black.png" width="820" alt="星屑灯の基板（左が表、右が裏）">

<br><br>

</div>


## しくみ

上下に重ねた 2 本の GM 管（ガイガー・ミュラー管）が、**同時に**反応したときだけ光ります。

<img src="images/muon_coincidence.jpg" width="820" alt="基板の上に 2 本のガイガー管を重ねた試作機。ミューオンが上から 2 本を貫き、基板の LED が光った瞬間（ラベル入り）">

身のまわりの放射線（ガンマ線）は、ふつう 1 本の管しか反応させません。2 本をまとめて突き抜けていくのは、地上ではほとんどが宇宙線のミューオンです。たまたま別々の反応が重なる偶然の一致は全体の 0.05% ほどなので、光るときの 99% 以上は偶然ではありません（[観測の記録](research/2026-11-cosmic-rays/)）。

宇宙線モードの光は、アナログの回路から生まれます。2 本のパルスが重なった一瞬だけコンデンサに電荷が入り、その信号をアナログのまま増幅して LED の光に変えるので、光はゆっくり、なめらかに消えていきます。v2 では、毎回同じ明るさで光るように、光り始めにマイコンがコンデンサを満タンまで足しています（設定の「明るさをそろえる」を切ると、回路だけで光ります）。

| | |
|---|---|
| 光る回数 | 1 分に 2 回ほど（45 時間の記録で平均 1.98 回。管を横に並べると約 3 分の 1 に減る） |
| 管 | J321 または M4011 × 2 |
| 電源 | USB-C（5V）。v1 は単三・単四 2 本でも 6 日ほど |
| 光り方 | 宇宙線（2 本同時） / 放射線（1 本ごと） / デジタル |

> わたくしといふ現象は／仮定された有機交流電燈の／ひとつの青い照明です
> — 宮沢賢治『春と修羅』序（基板の裏に縦書きで）

## v1 と v2

いま BOOTH で販売しているのは **v2** です。v1 は、電池でも動く最初の版です。

| | v1（2026-11） | v2（2026-12） |
|---|---|---|
| 形 | 基板の上に管を 2 本 | 黒いアルミの台。前面の窓に管を 2 本、天板のガラスドームの中に石 |
| 電源 | USB-C、または電池 | USB-C だけ（モバイルバッテリーでも切れない keep-alive つき） |
| マイコン | ATtiny1614 | ATtiny3217 |
| 明るさ・残光 | 基板の半固定抵抗 | Web モニターから変えられる |
| 記録 | PC につないでいる間だけ | 本体のフラッシュに残る（時計・気圧つき） |
| 回路と基板 | [hardware/](hardware/) | [hardware/v2/](hardware/v2/) |

光るきっかけと消え方は、どちらもアナログのままです（v2 は、明るさをそろえるために、マイコンが充電を少しだけ手伝います）。

## Web モニター

**https://monoradio102.github.io/stardust-lamp/**

基板を USB でパソコンにつなぐと、ブラウザで反応を見たり、記録したり、設定を変えたりできます。

- 管が反応した瞬間、画面の管が光る。2 本同時なら光の線が貫く
- 宇宙線の数、管ごとの数、高圧、電池の数字とグラフ（10 分〜7 日）
- 10 秒ごとの記録データと、1 ms 単位のイベントの流れ
- 光り方・高圧・同時の幅などの設定、プラトー測定、2 本の時間差の分布
- 記録はそのブラウザの中にだけ残り、どこにも送られません

**使い方**

1. パソコンの **Chrome か Edge** で開く（Web シリアルを使うため。Safari・Firefox・スマホは非対応）
2. 基板の SW1 を **RUN** にして USB でつなぐ
3. 「基板につなぐ」を押し、USB シリアル（CH340）のポートを選ぶ

つないでいないときは、デモの動きが流れます。

## ファーム

[`firmware/stardust/`](firmware/stardust/) — ATtiny1614、Arduino IDE ＋ megaTinyCore。変更の履歴は [CHANGELOG](firmware/stardust/CHANGELOG.md)、バージョンは git のタグ（`fw-1.4.0` など）。

| ボードの設定 | |
|---|---|
| Chip | ATtiny1614 |
| Clock | 20 MHz internal |
| millis()/micros() Timer | TCA0（TCD0 は高圧の駆動に使う） |
| Programmer | SerialUPDI - 230400 baud |

SW1 を **PROG** にして書き込み、**RUN** に戻してから使います。シリアルのコマンドとログの形は、`stardust.ino` の先頭に書いてあります。

## 回路と基板

[`hardware/v2/`](hardware/v2/) — v2（販売している版）の回路図（PDF）、ガーバー、BOM・部品の位置（JLCPCB の PCBA 用）、管の基板。

[`hardware/`](hardware/) — v1 の回路図、基板の図、各部のしくみ、測った結果。

## 観測の記録

[星屑灯で、宇宙線を研究する](research/2026-11-cosmic-rays/) — ランプ 1 台でできる 6 つの研究。宇宙線の到来のランダムさ、同時計数法、管の形からの計数率の予言、ミューオンの時間の遅れなど。

[研究レポートの型](research/report_prompt.md) — Web モニターで書き出した CSV と一緒に ChatGPT や Claude に渡すと、自分の星屑灯のレポートを書いてもらえるプロンプト。

## リポジトリの中身

```
index.html              Web モニター（GitHub Pages）
firmware/stardust/      ファームと変更履歴
hardware/               回路図・基板の図・説明（v1）
hardware/v2/            v2 の回路図・ガーバー・BOM・CPL
research/               研究レポート（解析のコードと図）
brand/                  ロゴ（SVG。文字もアウトライン化済み）とアイコン
images/                 写真
```

## 安全のために

この基板は GM 管を動かすために **約 400V** の高圧をつくります。動いている間は、高圧部（右上の「! 400V」の中）と管のクリップに触れないでください。止めたあとも、高圧が 10V 未満に下がるまで（10 秒ほど）待ってから触ります。

## 参加するには

不具合の報告、アイデア、観測の記録、直しの提案を歓迎します。[CONTRIBUTING.md](CONTRIBUTING.md) を見てください。

## 更新履歴

| 日付 | 内容 |
|---|---|
| 2026-12-05 | **v2 の回路図・ガーバー・BOM・部品の位置を公開**（[hardware/v2/](hardware/v2/)、メイン基板 v2.1、管の基板 v3）。README に v1 と v2 の違いを追加 |
| 2026-12-03 | [研究レポートの型](research/report_prompt.md)（AI に渡すプロンプト）を追加 |
| 2026-12-01 | Web モニターが v2 の基板に対応（明るさ・残光、管の見守り、診断、本体の記録） |
| 2026-11-29 | issue のひな形と[参加の手引き](CONTRIBUTING.md)を追加。名前とロゴを MIT の対象外に |
| 2026-11-10 | [紹介動画](https://youtu.be/LIFDgEcAJlk)へのリンクを追加 |
| 2026-11-09 | ファーム 1.6.0（管ごとの不感時間、均等なパルスの高圧駆動）。[研究論文](research/2026-11-cosmic-rays/)を追加 |
| 2026-11-07 | v1 のファーム、回路と基板の資料、ロゴを公開 |
| 2026-11-06 | Web モニターを公開 |

## ライセンス

回路・基板・ファーム・Web モニター・研究レポートは [MIT](LICENSE) です。

ただし、「星屑灯」「HOSHIKUZU-TŌ」の名前と、[brand/](brand/) のロゴは MIT の対象外です。改造したものや自分で作ったものを公開・販売するときは、別の名前とロゴを使ってください。「星屑灯をもとに作った」と書くのは歓迎です。

The name "星屑灯 / HOSHIKUZU-TŌ" and the logos in [brand/](brand/) are not covered by the MIT License. If you share or sell your own build or a modified version, please use a different name and logo. Saying it is "based on 星屑灯" is welcome.
