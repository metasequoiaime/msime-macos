# Privacy

Metasequoia IME for macOS (msime-macos) converts keystrokes, composition text and candidates locally, using the shared C++ engine and SQLite dictionaries stored under `~/Library/Application Support/metasequoiaime`. Local conversion never contacts the network. This document describes the optional online features that do, what each one sends, and how to turn each one off.

The defaults named below come from `resources/default_config/config.default.toml`. Your own settings live in `config.toml` in the data directory.

## Network features

**Cloud candidates are enabled by default.** `general.cloud_candidates` is `true`. While a composition is active, the typed spelling (pinyin, or romaji in Japanese mode) is sent over HTTPS to Google's input-tools service (`https://inputtools.google.com/request`) to fetch an extra candidate. Google receives that spelling, your IP address and standard request metadata. Committed text, dictionary content, learned frequencies and settings are not sent. It needs no credential, so it is active on a fresh install. Turn it off in 设置 → 整句与云候选, or set `cloud_candidates = false` under `[general]`.

**AI candidate suggestions are off by default.** `ai_assistant.enabled` is `false`. When you enable them and configure a provider, the segmented spelling and the surrounding composition context are sent to that provider's endpoint, and its privacy terms apply. Ollama and custom endpoints can be used without a token. The `jev` provider (`https://api.typesafe.ai/v1/systemone`) also receives matching local candidates, which can include entries from your user dictionary. These requests are not made while macOS reports Secure Event Input as active.

**Candidate translation is off by default.** Once you turn on 设置 → 翻译与英文候选, candidate text that the local dictionaries cannot gloss is sent to the translation service you selected: Bilibili Index-Translate by default, or Tencent Cloud, Alibaba Cloud, NiuTrans, your own DeepLX-compatible endpoint, or your AI assistant provider.

**Voice input is off by default.** `voice_input.voice_input` is `false`. After you turn it on, what happens to the recording depends on the recognizer you choose. The macOS on-device recognizer and the local sherpa-onnx models process audio on this Mac. The online recognizers (Doubao, OpenAI, SiliconFlow, Groq, Mistral, EveryAPI, Zhipu, MiniMax or a custom endpoint) receive the recorded audio. If text polishing is enabled and configured, the transcript is also sent to the configured Chat Completions endpoint. Polishing is not used with the macOS on-device recognizer.

**Sync is off by default.** When enabled, your settings, user dictionary and statistics are uploaded to the WebDAV or S3-compatible storage you configure. This project does not run a sync server. Credentials are not included.

**Model and dictionary downloads** happen only when you start them in the settings window. They fetch files from the source shown there and send nothing beyond an ordinary download request.

**The update check runs when you press the button.** 设置 → 关于 → 检查更新 fetches `https://msime.app/update.json`. A background check only runs when `appearance.auto_download_update` is `true`; it is `false` by default. Neither request carries an identifier beyond your IP address and a cache-busting timestamp.

## No telemetry

There is no analytics, telemetry or crash reporting that leaves this Mac, and no third-party SDK for those purposes is linked.

## Local data

- **Settings:** `config.toml` in the data directory. API tokens and passwords in it are encrypted with a random key that is kept in your login Keychain under the service `com.metasequoiaime.credential-protection`. Factory placeholders stay in plain text.
- **Learned words and frequencies:** `msime_user.db` in the data directory.
- **Statistics:** off by default. When enabled, `stats.db` stores counts of character classes, active typing time and candidate choices. It never stores text, application names or window titles, and it makes no network requests. You can clear it or set a retention period in 设置 → 统计.
- **Clipboard history:** off by default. When enabled it stores copied text locally, and it is cleared as soon as you switch it off.
- **Logs:** `~/Library/Logs/MetasequoiaIME`. They record lifecycle events, timing, text lengths and errors, not the text you type.

These files belong to your macOS user account and are protected by that account's file permissions.

## Permissions

Microphone and speech recognition access are requested when you first use voice input. Accessibility access is optional and is never requested automatically. If you grant it, voice shortcuts work in every input source, and simulated typing and Command+V commit modes become available.

## Uninstall

Removing `~/Library/Input Methods/msime-macos.app` leaves your data in place. To delete it as well, remove `~/Library/Application Support/metasequoiaime` and `~/Library/Logs/MetasequoiaIME`, then delete the `com.metasequoiaime.credential-protection` item in Keychain Access. Back up `msime_user.db` first if you want to keep your learned words.

## General

Metasequoia IME does not sell or share personal data, and using it does not create an account. Report security or privacy concerns privately as described in the organisation's [SECURITY.md](https://github.com/metasequoiaime/.github/blob/main/SECURITY.md).
