# 星屑灯に参加するには

星屑灯は、回路・基板・ファーム・Web モニター・研究レポートを [MIT ライセンス](LICENSE) で公開しています。
不具合の報告、アイデア、観測の記録、直しの提案、どれも歓迎です。

## Issue（報告・相談）

- [不具合の報告](https://github.com/monoradio102/stardust-lamp/issues/new?template=bug_report.yml): 光らない、数えない、Web モニターにつながらない、など
- [アイデア・観測の共有](https://github.com/monoradio102/stardust-lamp/issues/new?template=idea.yml): ほしい機能、測ってみた結果など
- 同じ話がもう出ていないか、先に [Issues](https://github.com/monoradio102/stardust-lamp/issues?q=is%3Aissue) を探してみてください
- 自宅の住所や、場所が分かる写真は載せないでください

ご注文・発送・返品のことは、Issue ではなく購入したお店（BOOTH）のメッセージからお願いします。

## プルリクエスト（直しの提案）

- 小さな直し（誤字、説明の追加、バグの修正）は、そのままプルリクエストを送ってください
- 大きな変更（回路、ログの形、コマンドの追加など）は、先に Issue で相談してもらえると、作業が無駄になりません
- ファームを変えたら、[`stardust.ino`](firmware/stardust/stardust.ino) の `FW_VERSION` を上げて、[CHANGELOG](firmware/stardust/CHANGELOG.md) に書いてください（決まりは CHANGELOG の冒頭）
- 実機で試したかどうかと、どの版の基板で試したかを書いてください

## 安全のために

この基板は GM 管のために **約 400V** をつくります。動いている間は、高圧部と管のクリップに触れないでください。
止めてから 10 秒ほど待ち、高圧が下がってから触ります。高圧まわりを変える提案は、試した方法と測った値を必ず添えてください。

## English

Issues and pull requests in English are welcome. Please use the issue templates, discuss large changes in an issue first, and never touch the HV section or tube clips while the board is powered (about 400 V).
