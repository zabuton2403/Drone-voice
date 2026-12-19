"use strict";

// ドローンがうまく動かないときの相談コーナー。
//   AI が使えるとき (server.py + Claude): AI コーチと会話する。答えは教えず、質問で一緒に原因を探す。
//   使えないとき (公開版・オフライン): 組み込みの「こまったナビ」(質問の木) で同じように考えていく。
// <section id="coach" class="card coach"></section> の中身をここで作る。app.js より後に読み込むこと。

(() => {
  const root = document.getElementById("coach");
  if (!root) return;

  const LEVEL = Number(document.body.dataset.level || 1);
  const KID = LEVEL === 1;
  // 超上級は、AI が使えない (こまったナビの) ときも入力欄を出し、入力した症状から質問をたどれる
  const ALWAYS_INPUT = LEVEL >= 4;
  const NAVI_PLACEHOLDER = "症状・NAK・ログの一部を入力 (例: 離陸直後に反転 / NAK TAKEOFF tilted)";
  const L = (kid, std) => (KID ? kid : std);

  // --- レベルごとの ことば ---------------------------------------------------

  const UI = {
    1: { title: "🤔 こまったら AI せんせいに そうだん", who: "AI せんせい",
         hello: "どう したの？ こまって いる ことを おしえてね。こたえは すぐには いわないよ。いっしょに げんいんを さがそう！",
         placeholder: "こまって いる ことを かいてね", send: "おくる", reset: "あたらしく そうだん",
         thinking: "かんがえ ちゅう…", navi: "こまったナビ", ai: "AI" },
    2: { title: "🤔 うまく動かないときは AI に相談", who: "AI コーチ",
         hello: "どうしましたか？ 困っていることを教えてください。答えをすぐ言うのではなく、質問しながら一緒に原因を探していきます。",
         placeholder: "困っていることを書いてください", send: "送る", reset: "新しく相談",
         thinking: "考え中…", navi: "こまったナビ", ai: "AI" },
    3: { title: "🤔 AI コーチに相談 (トラブルシューティング)", who: "AI コーチ",
         hello: "何が起きているか教えてください。観察 → 予想 → 実験 の順で、一緒に原因を絞り込みましょう。画面の詳しい情報やログも手がかりになります。",
         placeholder: "症状を書いてください (いつ・何をしたら・どうなった)", send: "送る", reset: "新しく相談",
         thinking: "考え中…", navi: "こまったナビ", ai: "AI" },
    4: { title: "🧠 AI ペアデバッグ", who: "AI",
         hello: "症状を教えてください。再現条件と、手元にある証拠 (シリアル出力・ログ・STATE・NAK) があれば一緒に。仮説を立てて、二分探索で切り分けていきましょう。",
         placeholder: "症状・再現条件・観測したログなど (Shift+Enter で改行)", send: "送信", reset: "新規セッション",
         thinking: "考え中…", navi: "こまったナビ", ai: "AI" },
  }[LEVEL];

  // 最初に出す「よくある こまりごと」
  const STARTERS = KID
    ? ["つながらない", "こえを きいて くれない", "とばない", "うかない・すぐ おちる", "かたむく・ひっくりかえる", "かってに おりる"]
    : LEVEL === 2
      ? ["ドローンとつながらない", "声で動かない", "離陸しない", "浮かない・すぐ落ちる", "傾く・ひっくり返る", "勝手に着陸する"]
      : LEVEL === 3
        ? ["接続できない", "音声コマンドが効かない", "離陸を断られる", "浮かない / 落ちる", "傾いてひっくり返る", "その場で回転する", "勝手に着陸する"]
        : ["BLE 接続が不安定", "離陸時に NAK", "離陸直後に反転", "ホバリング中に発振", "yaw が流れる", "途中でモーター停止"];

  // --- 画面を作る -----------------------------------------------------------

  root.innerHTML = `
    <div class="coachHead">
      <h2>${UI.title}</h2>
      <span class="coachMode" id="coachMode"></span>
      <button type="button" class="coachReset" id="coachReset">${UI.reset}</button>
    </div>
    <p class="coachSafety">${L(
      "⚠️ てで さわって しらべる ときは、かならず おとなの ひとと いっしょに。プロペラと バッテリーを はずしてね。",
      "⚠️ 手で触って調べるときは、必ずプロペラとバッテリーを外してから。けむり・におい・熱いときは、すぐ緊急停止してバッテリーを外し、先生を呼んでください。")}</p>
    <div class="coachLog" id="coachLog" aria-live="polite"></div>
    <div class="coachChoices" id="coachChoices"></div>
    <form class="coachForm" id="coachForm">
      <button type="button" class="coachMic" id="coachMic" title="${L("こえで いう", "音声で入力")}">🎤</button>
      <textarea id="coachInput" rows="${LEVEL >= 3 ? 2 : 1}" placeholder="${UI.placeholder}" maxlength="2000"></textarea>
      <button type="submit" class="coachSend">${UI.send}</button>
    </form>`;

  const logEl = root.querySelector("#coachLog");
  const choicesEl = root.querySelector("#coachChoices");
  const form = root.querySelector("#coachForm");
  const input = root.querySelector("#coachInput");
  const modeEl = root.querySelector("#coachMode");

  let mode = "navi";       // "ai" | "navi"
  let history = [];        // Claude API の形の会話 (assistant は サーバが返した content をそのまま)
  let busy = false;
  let currentNode = "start"; // こまったナビで いま聞いている質問

  // --- 表示 -----------------------------------------------------------------

  function escapeHtml(s) {
    return s.replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
  }

  // かんたんな Markdown (太字・コード・箇条書き) だけ表示する
  function renderText(text) {
    return escapeHtml(text)
      .replace(/```[a-z]*\n?([\s\S]*?)```/g, (_, code) => `<pre>${code}</pre>`)
      .replace(/`([^`\n]+)`/g, "<code>$1</code>")
      .replace(/\*\*([^*\n]+)\*\*/g, "<b>$1</b>")
      .replace(/^#{1,4}\s*(.+)$/gm, "<b>$1</b>")
      .replace(/^\s*[-*]\s+/gm, "• ");
  }

  function addBubble(who, text, cls = "") {
    const div = document.createElement("div");
    div.className = `cbubble ${who} ${cls}`;
    if (who === "bot") {
      const name = document.createElement("span");
      name.className = "cname";
      name.textContent = mode === "ai" ? UI.who : UI.navi;
      div.appendChild(name);
    }
    const body = document.createElement("div");
    body.innerHTML = renderText(text);
    div.appendChild(body);
    logEl.appendChild(div);
    logEl.scrollTop = logEl.scrollHeight;
    return div;
  }

  // choices: [[ラベル, 押したときの処理], ...]
  function setChoices(choices) {
    choicesEl.replaceChildren();
    for (const [label, action] of choices) {
      const b = document.createElement("button");
      b.type = "button";
      b.textContent = label;
      b.addEventListener("click", action);
      choicesEl.appendChild(b);
    }
  }

  function setMode(m, note = "") {
    mode = m;
    modeEl.textContent = m === "ai" ? `✨ ${UI.ai}` : `🧭 ${UI.navi}`;
    modeEl.title = note;
    modeEl.className = `coachMode ${m}`;
    form.hidden = m !== "ai" && !ALWAYS_INPUT;
    input.placeholder = m === "ai" ? UI.placeholder : NAVI_PLACEHOLDER;
  }

  // --- AI モード ------------------------------------------------------------

  // アプリの「いまの状態」を、相談の前に自動で付ける (AI が推理する手がかり)
  function contextText() {
    const snap = window.DroneApp ? window.DroneApp.snapshot() : {};
    const lines = Object.entries(snap).map(([k, v]) => `${k}: ${v}`);
    return `【いまの状態 (アプリが自動で付けたもの。生徒は見ていない)】\nレベル: ${LEVEL}\n${lines.join("\n")}`;
  }

  // AI の返事の最後の <choices>A|B</choices> をボタンにする
  function splitChoices(text) {
    const m = text.match(/<choices>([\s\S]*?)<\/choices>\s*$/);
    if (!m) return [text, []];
    const opts = m[1].split("|").map((s) => s.trim()).filter(Boolean).slice(0, 5);
    return [text.slice(0, m.index).trim(), opts];
  }

  async function askAi(text) {
    if (busy || !text.trim()) return;
    busy = true;
    setChoices([]);
    addBubble("you", text);
    const userMsg = { role: "user", content: [
      { type: "text", text: contextText() },
      { type: "text", text },
    ] };
    const wait = addBubble("bot", UI.thinking, "thinking");
    try {
      const res = await fetch("/api/ai/chat", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ level: LEVEL, messages: [...history, userMsg] }),
      });
      const data = await res.json();
      wait.remove();
      if (!res.ok || data.error) throw new Error(data.error || `HTTP ${res.status}`);
      history.push(userMsg, { role: "assistant", content: data.assistant_content });
      const [body, opts] = splitChoices(data.reply);
      addBubble("bot", body);
      setChoices(opts.map((o) => [o, () => askAi(o)]));
    } catch (e) {
      wait.remove();
      addBubble("bot", L(`ごめんね、いま AI に つながらないよ。（${e.message}）`,
        `AI に相談できませんでした (${e.message})`), "error");
      setChoices([
        [L("もう いちど おくる", "もう一度送る"), () => { setChoices([]); askAi(text); }],
        [L("こまったナビで しらべる", "こまったナビで調べる"), () => startNavi()],
      ]);
    } finally {
      busy = false;
    }
  }

  form.addEventListener("submit", (e) => {
    e.preventDefault();
    const text = input.value.trim();
    if (!text) return;
    input.value = "";
    if (mode === "ai") askAi(text);
    else naviInput(text);
  });
  input.addEventListener("keydown", (e) => {
    // Enter で送信、Shift+Enter で改行 (日本語の変換中は送らない)
    if (e.key === "Enter" && !e.shiftKey && !e.isComposing) {
      e.preventDefault();
      form.requestSubmit();
    }
  });

  // --- こまったナビ (オフラインの質問の木) ------------------------------------
  // k: 初級のことば / s: 中級以上のことば / t: 上級以上に足すヒント
  // opts: [初級ラベル, 中級以上ラベル, 次のノード]。opts がないノードは「ためしてみた結果」を聞く。

  const TRIED = [["なおった！", "直った！", "fixed"], ["まだ なおらない", "まだ直らない", "notyet"]];

  const TREE = {
    start: {
      k: "どう したの？ こまって いる ことを えらんでね。いっしょに げんいんを さがそう！",
      s: "どんなことで困っていますか？ 一緒に原因を探しましょう。",
      opts: [
        ["つながらない", "ドローンとつながらない", "connect"],
        ["こえを きいて くれない", "声で動かない", "voice"],
        ["とばない", "離陸しない (プロペラが回らない)", "takeoff"],
        ["うかない・すぐ おちる", "浮かない・すぐ落ちる", "lift"],
        ["かたむく・ひっくりかえる", "傾く・ひっくり返る", "tilt"],
        ["ながされる・まわっちゃう", "流される・回ってしまう", "drift"],
        ["かってに おりる・とまる", "勝手に着陸する・止まる", "stops"],
      ],
    },
    connect: {
      k: "がめんの みぎうえ には なんて でて いる？",
      s: "画面の右上の表示には何と出ていますか？",
      opts: [["れんしゅう モード", "練習モード", "c_practice"], ["つながって いない", "未接続", "c_list"], ["へんじが ない", "応答なし", "c_noreply"]],
    },
    c_practice: {
      k: "「れんしゅう モード」は、どんな ときに でると おもう？ つかって いる きかい（パソコン・iPhone など）と、ブラウザの なまえを たしかめて みよう。",
      s: "「練習モード」はどんなときに出ると思いますか？ 使っている端末 (PC・スマホ) とブラウザの種類を確かめてみましょう。",
      t: "ヒント: Bluetooth でつなぐ機能 (Web Bluetooth) に対応しているブラウザはどれでしょう？",
      opts: [["iPhone・iPad だった", "iPhone / iPad だった", "c_ios"], ["パソコンの Chrome・Edge", "PC の Chrome / Edge だった", "c_bt_off"], ["ほかの ブラウザ", "それ以外のブラウザ", "c_browser"]],
    },
    c_ios: {
      k: "iPhone と iPad の ブラウザは、Bluetooth で ドローンと はなせないんだ。ほかに つかえそうな きかいは あるかな？",
      s: "iPhone / iPad のブラウザは、Bluetooth でドローンとつなぐ機能に対応していません。ほかに使える端末はありますか？",
      t: "Android の Chrome、PC の Chrome / Edge なら使えます。",
    },
    c_browser: {
      k: "Chrome（クローム）か Edge（エッジ）で ひらきなおしたら、どう なるかな？ ためして みよう。",
      s: "Chrome か Edge で開き直したらどうなるか、予想してから試してみましょう。",
    },
    c_bt_off: {
      k: "パソコンの Bluetooth は オンに なって いるかな？ どこを みたら わかるか、おとなの ひとと いっしょに さがして みよう。",
      s: "PC の Bluetooth はオンになっていますか？ どこを見れば確かめられるでしょう？",
    },
    c_list: {
      k: "「Bluetooth で つなぐ」を おしたら、ドローンの なまえの いちらんに じぶんの ドローンは でて きた？",
      s: "「Bluetooth で接続」を押すと出る一覧に、自分の機体 (DroneVoice-番号) は出てきましたか？",
      opts: [["でてきた", "出てきた", "c_listed"], ["でて こない", "出てこない", "c_notlisted"], ["ボタンが ない", "ボタンがない", "c_practice"]],
    },
    c_notlisted: {
      k: "ドローンの でんげんは はいって いるかな？ ESP32（ちいさな きばん）の ランプを みて みよう。それと、ほかの ひとが さきに つないで いないかな？",
      s: "ドローンの電源は入っていますか？ ESP32 のランプを見てみましょう。また、ドローンは一度に 1 台としかつながれません。ほかの端末が先につないでいませんか？",
      t: "シリアルモニタに「Bluetooth 待機中: 名前=…」と出ていれば、ESP32 は待っている状態です。",
    },
    c_listed: {
      k: "なまえを えらんで「ペア せってい」を おしたあと、🚁の ふきだしには なんて でた？",
      s: "名前を選んで「ペア設定」を押したあと、ドローンの吹き出しには何と出ましたか？",
      t: "画面のログにも手がかりがあるかもしれません。",
      opts: [["つなげなかった", "接続できなかった", "c_notlisted"], ["つながるけど すぐ きれる", "つながるがすぐ切れる", "c_noreply"]],
    },
    c_noreply: {
      k: "ドローンと パソコンは どのくらい はなれて いる？ ちかづけたら どう なるかな？ それと、ページを ひらきなおしたら「つなぐ」を もう いちど おす ひつようが あるよ。",
      s: "ドローンと端末の距離はどのくらいですか？ 近づけたら変わるか試してみましょう。なお、ページを開き直した後は、もう一度「接続」を押す必要があります。",
    },
    voice: {
      k: "マイクを おして はなした とき、きいた ことばの ふきだし（きいろ）は かわった？",
      s: "マイクを押して話したとき、「聞こえた言葉」の吹き出しは変わりましたか？",
      opts: [["かわらない", "変わらない", "v_nochange"], ["ちがう ことばに なる", "違う言葉になる", "v_wrong"], ["あってるのに うごかない", "合っているのに動かない", "v_right"]],
    },
    v_nochange: {
      k: "ことばが とどいて いないみたいだね。マイクを つかって いいよ（きょか）に なって いるかな？ それと、インターネットには つながって いる？",
      s: "声がアプリに届いていないようです。マイクの使用を「許可」していますか？ また、音声認識はインターネットを使いますが、つながっていますか？",
      t: "ブラウザのアドレスバーのマイクのアイコンも見てみましょう。",
    },
    v_wrong: {
      k: "でて きた ことばと、いった ことばを くらべて みよう。どこが ちがう？ ゆっくり はっきり、みじかく いったら かわるかな？",
      s: "表示された言葉と、言った言葉を比べてみましょう。どこが違いますか？ ゆっくり・はっきり・短く言うと変わるか試してみましょう。",
      t: "画面下の「こんなふうに言ってみよう」の例と比べるのもよい方法です。",
    },
    v_right: {
      k: "🚁の ふきだしには なんて でた？「とどかなかったよ」って でて いない？",
      s: "ドローンの吹き出しには何と出ましたか？「届いていません」と出ていませんか？",
      opts: [["とどかなかった", "届いていない", "connect"], ["ほかの ことば", "ほかのメッセージ", "takeoff"]],
    },
    takeoff: {
      k: "「とぶ」を おした とき、🚁の ふきだしには なんて でた？",
      s: "「離陸」を押したとき、ドローンの吹き出しには何と出ましたか？",
      opts: [
        ["センサーが みつからない", "センサー (IMU) が見つからない・読めない", "t_imu"],
        ["かたむいて いる", "傾いている", "t_tilt"],
        ["とどかなかった", "届いていない", "connect"],
        ["とぶよ って でたのに まわらない", "「離陸します」と出たのに回らない", "t_nospin"],
      ],
    },
    t_imu: {
      k: "センサーは、かたむきを はかる ちいさな ぶひんだよ。ESP32と せんで つながって いるけど、ぬけたり はずれたり して いないかな？ おとなの ひとと いっしょに、バッテリーを はずしてから みて みよう。",
      s: "IMU (傾きを測るセンサー) は ESP32 と 4 本の線でつながっています。抜けたり外れたりしていないか、バッテリーを外してから先生と一緒に確かめてみましょう。",
      t: "シリアルモニタの起動メッセージに [IMU] OK は出ていますか？ 出ていないなら、SDA / SCL / 3V3 / GND のどれが怪しいでしょう？",
    },
    t_tilt: {
      k: "ドローンを おいた ばしょは たいら かな？ たいらか どうか、どうやって たしかめられる？",
      s: "機体を置いた場所は水平ですか？ 水平かどうかを確かめる方法を考えてみましょう。",
      opts: [["たいらに したら とんだ", "水平にしたら直った", "fixed"], ["たいらでも でる", "水平でも出る", "t_tilt2"]],
    },
    t_tilt2: {
      k: "センサーの むきが、ドローンの つくりと あって いないのかも。おとなの ひとに「センサーの むき」を みて もらおう。",
      s: "センサーの付け方と、ドローンが思っている向きが合っていないのかもしれません。IMU はどちらの面を上にして付いていますか？",
      t: "シリアルで IMU を表示して、水平に置いたときの roll / pitch を見てみましょう。FLIP の設定は合っていますか？",
    },
    t_nospin: {
      k: "プロペラは 4つとも まわらない？ それとも まわらないのは ひとつだけ？",
      s: "回らないのは 4 つともですか？ それとも一部だけですか？",
      opts: [["ぜんぶ まわらない", "全部回らない", "t_none"], ["ひとつ だけ", "一部だけ", "t_one"]],
    },
    t_none: {
      k: "モーターを まわす ちからは どこから くるかな？ バッテリーは つないで ある？ じゅうでん して ある？",
      s: "モーターを回すエネルギーはどこから来るでしょう？ バッテリーはつながっていて、充電されていますか？",
      t: "ファームウェアの SIMULATION が true のまま書き込んでいませんか？ シリアルモニタには何が出ていますか？",
    },
    t_one: {
      k: "まわらない モーターは どこ（まえ・うしろ・みぎ・ひだり）？ おとなの ひとに、その モーターの せんを みて もらおう。",
      s: "回らないモーターは、どの位置 (左前・右前・右後・左後) ですか？ そのモーターの線を確かめてみましょう。",
      t: "プロペラを外して、シリアルで MOTOR 1 20 〜 MOTOR 4 20 と 1 個ずつ回すと、どれがおかしいか切り分けられます。",
    },
    lift: {
      k: "プロペラは まわって いるのに うかない？ ちょっと うくけど すぐ おちる？",
      s: "プロペラは回っているのに浮かないのですか？ 少し浮いてすぐ落ちるのですか？",
      opts: [["ぜんぜん うかない", "全く浮かない", "l_none"], ["すぐ おちる", "すぐ落ちる", "l_weak"], ["うえに いきつづける", "上がり続ける", "l_high"]],
    },
    l_none: {
      k: "プロペラが おこす かぜは、うえと した どっちに ふいて いる？ てを ちかづけずに、かみを ちかづけて しらべて みよう（おとなの ひとと）。",
      s: "プロペラの風は上と下、どちらに吹いていますか？ 手ではなく紙を近づけて確かめてみましょう (先生と一緒に)。",
      t: "プロペラは付ける位置と向きが決まっています (対角が同じ回転方向)。風が上向きのモーターはありませんか？",
    },
    l_weak: {
      k: "バッテリーを じゅうでん したら、かわるかな？ ためして みよう。",
      s: "バッテリーを充電したら変わるでしょうか？ 試して結果を比べてみましょう。",
      t: "ホバリングの強さはシリアルの POWER で調整できます。今の値でちょうどよいか、どう確かめますか？",
    },
    l_high: {
      k: "ドローンの「うく ちから」が つよすぎるのかも。おとなの ひとに「ホバリングの つよさ」を すこし さげて もらったら どう なるかな？",
      s: "浮く力が強すぎるのかもしれません。ホバリングの強さを少し下げたらどうなるか、予想してから試してみましょう。",
      t: "シリアルの POWER の値を 5 ずつ変えて記録すると、ちょうどよい値が見つけやすくなります。",
    },
    tilt: {
      k: "いつも おなじ ほうこうに かたむく？ それとも、とんだ しゅんかんに ひっくりかえる？",
      s: "いつも同じ方向に傾きますか？ それとも離陸した瞬間にひっくり返りますか？",
      opts: [["いつも おなじ ほう", "いつも同じ方向", "ti_same"], ["すぐ ひっくりかえる", "すぐひっくり返る", "ti_flip"], ["ゆらゆら ゆれる", "小刻みに揺れる", "ti_shake"]],
    },
    ti_same: {
      k: "かたむく ほうに ある モーターや プロペラを しらべて みよう。ほかと くらべて ちがう ところは ないかな？ バッテリーの いちも みて みよう。",
      s: "傾く側のモーターやプロペラを、ほかと比べてみましょう。違うところはありませんか？ バッテリーの位置 (重心) も見てみましょう。",
      t: "離陸前に水平な場所に置きましたか？ アームの 1.5 秒で、置いた向きを水平として覚えます。",
    },
    ti_flip: {
      k: "おとなの ひとに ドローンを もって もらって、すこし かたむけて みよう（プロペラは はずして）。さがった ほうの モーターは つよく なる？ よわく なる？",
      s: "プロペラを外して機体を手で持ち、少し傾けてみましょう。下がった側のモーターは強くなりますか？ 弱くなりますか？ 本来はどうなるべきでしょう？",
      t: "逆なら、IMU の向き (FLIP・符号) か、モーターの番号と位置 (PINS) が怪しいです。どちらなのかを切り分ける実験を考えてみましょう。シリアルの IMU と MOTOR が使えます。",
      opts: [["つよく なる", "強くなる", "ti_prop"], ["よわく なる", "弱くなる", "ti_wrong"], ["わからない", "わからない", "ti_unsure"]],
    },
    ti_prop: {
      k: "センサーは ただしく はたらいて いるみたい！ じゃあ、プロペラの つける ばしょと むきは あって いるかな？ ななめ どうしで おなじ むき だよ。",
      s: "センサーと制御は正しく働いていそうです。では、プロペラの付ける場所と向きは合っていますか？ 対角どうしが同じ回転方向になるはずです。",
    },
    ti_wrong: {
      k: "ドローンが「かたむいた ほう」を まちがえて おぼえて いるのかも。おとなの ひとに センサーの むきと モーターの じゅんばんを みて もらおう。",
      s: "ドローンが傾きの向きを読み違えているか、モーターの位置がずれているのかもしれません。どちらなのかを確かめる方法を考えてみましょう。",
      t: "シリアルで IMU を表示し、右を下げる → roll +、前を下げる → pitch + になるか見ます。合っていれば、MOTOR 1〜4 で番号と位置を確かめます。",
    },
    ti_unsure: {
      k: "ゆっくり もう いちど やって みよう。モーターの おとが かわる ところを きいて みてね。",
      s: "もう一度ゆっくり傾けて、モーターの音の変化に注目してみましょう。",
      opts: [["つよく なる", "強くなる", "ti_prop"], ["よわく なる", "弱くなる", "ti_wrong"]],
    },
    ti_shake: {
      k: "ドローンの なかで、ぐらぐら して いる ぶひんは ないかな？ とくに センサーの ところを みて みよう。",
      s: "機体の中に、ぐらぐらしている部品はありませんか？ 特にセンサー (IMU) の固定を見てみましょう。",
      t: "固定に問題がなければ、制御 (PID) が強すぎるのかもしれません。RATE_P / RATE_D を変えると揺れ方はどう変わると予想しますか？",
    },
    drift: {
      k: "この ドローンは、じぶんが どこに いるかを はかる センサーを もって いないんだ。だから すこし ながされるのは ふつうだよ。どんな ふうに うごいちゃう？",
      s: "このドローンには位置を測るセンサーがないので、少し流されるのは正常です。どんなふうに動いてしまいますか？",
      opts: [["くるくる まわる", "その場で回転する", "d_spin"], ["おおきく ながされる", "大きく流される", "d_drift"]],
    },
    d_spin: {
      k: "プロペラが まわる むきを みて みよう。ななめ どうしで おなじ むきに なって いるかな？",
      s: "プロペラの回転方向を確かめてみましょう。対角どうしで同じ向きになっていますか？ なぜそれが大事なのか、反作用で考えてみましょう。",
      t: "ブラシモーターの回る向きは、モーターの線の +/- で変わります。",
    },
    d_drift: {
      k: "いつも おなじ ほうに ながされる？ バッテリーの いちを かえたら、ながされかたは かわるかな？ かぜ（エアコン）も みて みよう。",
      s: "いつも同じ方向に流されますか？ バッテリーの位置 (重心) を変えたら流れ方が変わるか、試してみましょう。エアコンの風はありませんか？",
    },
    stops: {
      k: "おりる まえに、🚁の ふきだしには なんて でた？",
      s: "止まる前に、ドローンの吹き出しやログには何と出ましたか？",
      opts: [["つながりが きれた", "接続が切れた", "s_link"], ["いきなり とまって おちた", "いきなり止まって落ちた", "s_drop"], ["なにも でない", "何も出ていない", "s_link"]],
    },
    s_link: {
      k: "とばして いる とき、アプリの がめんは まえに だして いた？ ほかの がめんに きりかえたり、はなれすぎたり して いない？",
      s: "飛ばしている間、アプリの画面 (タブ) は前に出していましたか？ ほかの画面に切り替えたり、離れすぎたりしていませんか？ ドローンは、アプリからの合図が途切れると安全のために着陸します。",
      t: "合図 (ハートビート) は 0.2 秒ごとで、1.5 秒途切れると自動着陸します。",
    },
    s_drop: {
      k: "ドローンが おおきく かたむいた ときは、あんぜんの ために プロペラが とまるよ。とまる まえに かたむいて いなかった？",
      s: "60 度以上傾くと、墜落とみなしてモーターが止まります。止まる直前に大きく傾いていませんでしたか？",
      t: "傾いていなかったなら、IMU の値が止まった可能性があります。シリアルに「[IMU] 値が止まりました」と出ていませんか？",
      opts: [["かたむいて いた", "傾いていた", "tilt"], ["かたむいて いない", "傾いていない", "t_imu"]],
    },
    fixed: {
      k: "やったね！🎉 げんいんは なんだったと おもう？ じぶんの ことばで ノートに かいて おこう。つぎに おなじ ことが あったら、どう する？",
      s: "直りましたね！🎉 原因は何だったと思いますか？ 自分の言葉でノートに書いておきましょう。次に同じことが起きたら、どこから調べますか？",
      opts: [["さいしょから", "最初から", "start"]],
    },
    notyet: {
      k: "だいじょうぶ、げんいんは ひとつずつ しらべれば みつかるよ。べつの ところを しらべて みよう。わからなく なったら、せんせいにも きいてみてね。",
      s: "大丈夫、原因は一つずつ確かめれば見つかります。別の可能性を調べてみましょう。行き詰まったら先生にも相談しましょう。",
      opts: [["べつの ことを しらべる", "別のことを調べる", "start"]],
    },
  };

  function showNode(id, picked) {
    const node = TREE[id];
    currentNode = id;
    if (picked) addBubble("you", picked);
    let text = KID ? node.k : node.s;
    if (node.t && LEVEL >= 3) text += `\n💡 ${node.t}`;
    if (!node.opts) text += L("\nためして みて、どう だった？", "\n試してみて、どうでしたか？");
    addBubble("bot", text);
    setChoices((node.opts || TRIED).map(([k, s, next]) => {
      const label = KID ? k : s;
      return [label, () => showNode(next, label)];
    }));
  }

  // 入力した言葉から、こまったナビのどの質問に進むかを決める (超上級)。
  // 上ほど具体的なので、先に判定する。
  const NAVI_KEYWORDS = [
    [/直った|なおった|治った|解決/, "fixed"],
    [/no_imu|imu_read|\[IMU\]|IMU.*(見つから|読め|OK|止ま)|センサ.*(見つから|読め)/i, "t_imu"],
    [/tilted|傾きすぎ|水平.*(置|お)/i, "t_tilt"],
    [/ハートビート|heartbeat|HB|(勝手|自動).*(着陸|降り)|途中で.*(降り|着陸)/i, "s_link"],
    [/60\s*(度|°)|(突然|いきなり).*(止ま|停止|落ち)|モーター.*停止/, "s_drop"],
    [/発振|振動|揺れ|ゆれ|ガタガタ|ぶるぶる|PID|RATE_|ゲイン/i, "ti_shake"],
    [/反転|ひっくり|転覆|flip/i, "ti_flip"],
    [/上がり続け|上昇し続け|止まらず上/, "l_high"],
    [/1\s*(個|つ)だけ|一部.*(回らない|弱い)|MOTOR\s*[1-4]/i, "t_one"],
    [/回らない|まわらない|SIMULATION|動かない.*モーター|モーター.*動かない/i, "t_nospin"],
    [/浮かない|うかない|上がらない|推力|POWER|すぐ落ち/i, "lift"],
    [/yaw|ヨー|回転し|くるくる|回ってしま|スピン/i, "d_spin"],
    [/流され|ドリフト|drift|横に/i, "d_drift"],
    [/傾く|傾い|かたむ|roll|pitch|ロール|ピッチ/i, "tilt"],
    [/NAK|離陸.*(しない|できない|断|拒否)|TAKEOFF/i, "takeoff"],
    [/音声|声|マイク|認識|speech|聞き取/i, "voice"],
    [/iPhone|iPad|iOS|Safari/i, "c_ios"],
    [/練習モード|れんしゅう/, "c_practice"],
    [/一覧|出てこない|見つからない|スキャン|requestDevice/i, "c_notlisted"],
    [/すぐ切れ|切断|応答なし|GATT|disconnect/i, "c_noreply"],
    [/接続|つなが|BLE|Bluetooth|ペア/i, "connect"],
  ];

  function naviInput(text) {
    addBubble("you", text);
    const t = text.normalize("NFKC");
    // 1. いまの質問の選択肢に合う言葉なら、その答えとして進む
    const opts = TREE[currentNode].opts || TRIED;
    const hit = opts.find(([k, s]) => [k, s].some((label) => {
      const l = label.normalize("NFKC").replace(/[\s・()（）「」]/g, "");
      const u = t.replace(/[\s・()（）「」]/g, "");
      return l && u && (l.includes(u) || u.includes(l));
    }));
    if (hit) { showNode(hit[2]); return; }
    // 2. 症状の言葉から、合う質問に進む
    const kw = NAVI_KEYWORDS.find(([re]) => re.test(t));
    if (kw) { showNode(kw[1]); return; }
    addBubble("bot", "その内容に合う項目が見つかりませんでした。別の言葉 (例: 「浮かない」「発振」「NAK tilted」) で入力するか、下から近いものを選んでください。", "note");
    showNode("start");
  }

  // --- はじめる -------------------------------------------------------------

  function startAi() {
    history = [];
    logEl.replaceChildren();
    addBubble("bot", UI.hello);
    setChoices(STARTERS.map((s) => [s, () => askAi(s)]));
  }

  function startNavi(note) {
    setMode("navi", note);
    logEl.replaceChildren();
    if (note) addBubble("bot", note, "note");
    if (ALWAYS_INPUT) addBubble("bot", "下の欄に、症状やログの一部 (例: 「離陸直後に反転」「NAK TAKEOFF tilted」) を入力しても探せます。", "note");
    showNode("start");
  }

  let aiAvailable = false;

  function reset() {
    if (aiAvailable) {
      setMode("ai");
      startAi();
    } else {
      startNavi();
    }
  }
  root.querySelector("#coachReset").addEventListener("click", reset);

  async function init() {
    const standalone = window.DroneApp?.isStandalone();
    if (!standalone) {
      try {
        const s = await (await fetch("/api/ai/status")).json();
        aiAvailable = !!s.available;
        if (!aiAvailable) {
          startNavi(L("（いまは AI が つかえないので、こまったナビで いっしょに しらべるよ）",
            `いまは AI に相談できないため、こまったナビで調べます。${LEVEL >= 3 && s.reason ? `\n(${s.reason})` : ""}`));
          return;
        }
      } catch (_) { /* サーバなし */ }
    }
    if (aiAvailable) reset();
    else startNavi();
  }
  // app.js が「公開版かどうか」を決めてから始める
  window.addEventListener("drone-app-ready", init, { once: true });

  // --- 相談を こえで いう (マイク) -------------------------------------------

  const Recognition = window.SpeechRecognition || window.webkitSpeechRecognition;
  const micBtn = root.querySelector("#coachMic");
  let rec = null;

  if (!Recognition) {
    micBtn.hidden = true;
  } else {
    micBtn.addEventListener("click", () => {
      if (rec) { rec.stop(); return; }
      window.DroneApp?.stopMic(); // ドローン操作のマイクと同時には使えない
      rec = new Recognition();
      rec.lang = "ja-JP";
      rec.interimResults = true;
      micBtn.classList.add("on");
      rec.onresult = (ev) => {
        const res = ev.results[ev.results.length - 1];
        input.value = res[0].transcript;
        if (res.isFinal && KID) { // 小学生は ことばを いったら そのまま おくる
          const t = input.value;
          input.value = "";
          askAi(t);
        }
      };
      rec.onend = () => { rec = null; micBtn.classList.remove("on"); };
      rec.onerror = () => {};
      try { rec.start(); } catch (_) { rec = null; micBtn.classList.remove("on"); }
    });
    window.addEventListener("drone-mic-start", () => rec?.stop());
  }
})();
