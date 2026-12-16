# 授業用の資料 (こえで ドローン)

学校の講座で「こえで ドローン」を使うための資料です。

| ファイル | 内容 | 使う人 |
|---|---|---|
| [teacher_guide.md](teacher_guide.md) | 授業の手引き: ねらい、90 分の流れ、準備、安全管理、答え、技術メモ、こまったとき | 先生 |
| [worksheet.html](worksheet.html) | ワークシート (A4 × 3 ページ)。ブラウザで開いて印刷する | 生徒 |
| [data/voice_phrases.csv](data/voice_phrases.csv) | ことばクイズの教材データ: 言い方と、それがどの命令になるか (39 個) | 先生 (掲示物・クイズ作り) |

手引きの数値とクイズの答えはプログラムと突き合わせてあります。プログラムを変えたら確認してください:

```powershell
python3.15 -m unittest discover -s pc_app\tests -v
```

(`pc_app/tests/test_lesson_materials.py` が、CSV の答え・ワークシートの言葉・手引きの数値を確認します)
