# Contributing to Ondos

## Rules
1. **Never commit to `main` directly.** `main` is protected and only changes through Pull Requests.
2. **Work only in your module's folder** (`tilting-platform/`, `glove-controller/`, `vision/`, `auto-controller/`, `control-station/`). Shared code goes in `shared/`, documents in `docs/<module>/`. A change in `shared/` needs the agreement of the modules that use it.
3. **Integration is allowed.** Work runs in three tracks: integration (the INT tests of design document 9.1 on the bench), port (the C++ versions of the modules) and hardware (platform, bench). A module still never imports code from another module's folder; modules talk only through the bus.
4. **Your git email must be verified on your GitHub account**, or your commits will not be counted. Check with `git config user.email`.
5. Don't commit large binaries (videos, archives, recordings). Share them on Drive. Small model files in `auto-controller/ai/models/` are the exception.
6. **Topic names and message fields come only from `shared/interfaces/`.** Nobody types a topic string by hand.
7. **Tests:** every test of your module has its inputs in `<module>/fixtures/<TEST-ID>/` (inputs + README) and prints PASS or FAIL. C++ tests run with `run_test <TEST-ID>` (one executable per module). Until a module switches to C++, its `python run_test.py <TEST-ID>` stays and runs against the C++ binaries where it can. A module test never needs another module.
8. **Write clean, readable code.** This applies to everyone, and to every AI tool you use: tell it to read this file first, and review what it writes before you commit. AI tools never commit, push or merge: you read the diff and commit yourself.
9. **Stay in line with the Module Design Document** (`docs/module-design/`). Code follows the document: its parts, interfaces, requirements and tests. If your work needs something that is not in the document (a new field or topic, a new class, a different behaviour or parameter), do not decide alone. Write it in the issue and tell your module team; if it touches an interface or another module, tell Arif. The document is updated afterwards.

## Clean code

- **One function, one job.** A function does one thing and its name says what. If you need "and" to describe it, split it. Keep functions short enough to read without scrolling.
- **Follow the design document's structure.** Classes, files and function names come from the module's parts table (X.5) and interface tables. Do not invent a different layout; one class per file is the default.
- **Names tell the story.** Clear names instead of comments: `ball_position_mm`, not `p`. Units are part of the name (`tilt_x_deg`, `timeout_ms`).
- **No magic numbers.** Thresholds, timeouts and gains are named constants or variables (from `shared/interfaces/` where they exist), never bare numbers in the middle of code.
- **No copy-paste.** The same logic twice becomes one function. Shared helpers go in `shared/`.
- **Keep it simple.** No clever one-liners, deep nesting or unused code. Return early instead of nesting `if` blocks.
- **Comments explain why, not what.** Add type hints (Python) and types (TypeScript) on public functions.
- **Change only what the task needs.** Do not reformat or rewrite code unrelated to your issue; it makes reviews hard.
- **Reviewers:** a Pull Request that is hard to read is sent back, however well it works.

## C++ port

The goal, the current phase, the calendar and who does what are in [docs/porting/PORTING.md](docs/porting/PORTING.md). These rules hold until the final cleanup PR.

- **Where:** C++ code goes in `<module>/cpp/`, shared C++ in `shared/cpp/`. Python files stay where they are until their module switches. The final cleanup PR moves each `<module>/cpp/` to the module root.
- **Interfaces stay:** topics, schemas, the envelope, the IF contracts and the test IDs do not change in a port PR. A C++ module does not know whether the module on the other side of a topic is Python or C++; no compatibility code is written.
- **Python is frozen:** no new features. Small fixes needed for integration (a value, an address, a small rule) are allowed; they get the label `also-fix-in-cpp` and a link to the port issue. If the module's C++ version is already in progress, the fix goes into C++.
- **A part that must change while its module still runs Python** changes in Python and in C++ in the same issue; the comparison test enforces it.
- **Translate behaviour, not lines.** The Python class and its tests are the specification. Write natural C++ for one event loop.
- **One event loop per process:** serial data, MQTT messages and timers are handled one after another in one thread, so no locks. Blocking work (camera frames, edit detection, file dialogs, heavy computation) runs in a helper thread and posts its result into the loop's queue; for high-rate data only the latest value is kept.
- **Safety checks stay:** the freshness checks, the bridge's 300 ms gate on `game/state`, the firmware's own checks and the E-stop path. They must work even if the launcher is not used or crashes.
- **C++ code:** C++17 (required, no compiler extensions); MSVC 2022 on Windows, the gcc of Ubuntu 24.04 on Linux. RAII for every resource; no raw `new` / `delete`. Warnings are errors in our code (`-Wall -Wextra -Werror`, `/W4 /WX`). Headers shared with the firmware (`ondos_framing.h`, `ondos_packets.h`) must keep compiling on the ESP32 (`gnu++17`). Libraries: see PORTING.md.
- **Comparison test:** every part PR feeds the same inputs to the Python class and the C++ class; the Python output is saved as golden data and the C++ test must match it. Existing fixtures are used where they fit.
- **Runner rule:** a file or fixture that a Python runner imports is deleted only in the PR that ports that runner. The Python code of `shared/` is deleted last.
- **Part PR:** adds C++ only; builds in CI on Windows and Linux; its unit tests and its comparison test pass; the author can explain the code; one approval.
- **Switch PR (one per module):** the module runs as C++; its requirement tests pass against the C++ binary; its INT tests pass on the bench; its Python files and the runner parts that used them are deleted in the same PR; its launcher setting becomes `cpp`; its README says how to build, run and test it.
- **CI green before merge:** the Linux build, the Windows build and the tests are required checks. Hardware tests are skipped explicitly ("needs hardware"), never counted as passed.
- **Ownership:** whoever wrote a part in the earlier issues ports it and its tests.
- **Reviews:** tag the reviewer; if there is no reply, message or call. A review should not take half a day.

## Labels

Every issue gets one track label and the label of every module it involves. Project-wide issues get `module: shared`.

| Label | Meaning |
| --- | --- |
| `track: infra` | Build, CI, `shared/cpp`, launcher, broker settings, tools |
| `track: port` | A C++ part of a module, or a module's switch to C++ |
| `track: integration` | INT tests on the bench and the fixes they need |
| `track: hardware` | Platform build, bench set-up, hardware measurements |
| `track: docs` | Documents, guides, the presentation |
| `track: cleanup` | Deleting code that is no longer needed |
| `module: shared` | `shared/` and project-wide work |
| `module: A` … `module: E` | A Tilting Platform, B Glove Controller, C Vision, D Auto Controller, E Control Station |
| `also-fix-in-cpp` | A fix made in Python during integration that must also go into the C++ version |

## AI tools

AI tools are allowed, and every rule in this file applies to them. Tell the tool:

1. Before every task, read [docs/porting/PORTING.md](docs/porting/PORTING.md) and this file. Find your module's row and the current phase.
2. Translate behaviour, not lines: give it the behaviour and the tests of a part, never "translate this file". The Python class and its tests are the specification; write natural C++ for one event loop.
3. Never change topics, schemas, `shared/` or another module's files on its own. If the task needs such a change, write it in the issue.
4. Never commit, push or merge. You read the diff and commit yourself, and you must be able to explain the code in your PR.

## Branch names
`<module-folder>/<short-description>`, e.g. `glove-controller/imu-filter`, `vision/cpp-maze-reader`, `shared/bus-helper`, `docs/glove-spec`.
Integration work: `integration/<what>`, e.g. `integration/glove-platform`.

## Workflow
```bash
git checkout main
git pull
git checkout -b glove-controller/imu-filter
# work, commit small and often
git push -u origin glove-controller/imu-filter
```
Then open a Pull Request on GitHub, get **1 approval** (from your module team if possible) and click **Merge pull request**. The branch is deleted automatically.

- Keep branches short-lived (a few days at most). Merge working pieces early.
- If your branch lives longer, update it with `git pull origin main`.
- One person per branch.
- When you work with someone, add `Co-authored-by: Name <email>` to the commit message.
- Integration PRs need one approval from each module involved.

## Milestone tags
`v0.1-proposal` → `v0.2-proposal` → `v0.3-module-demo` → `v1.0-final` (planned)

---

# Katkı Kuralları (Türkçe)

1. **`main`'e asla doğrudan commit atmayın.** `main` korumalıdır, sadece Pull Request ile değişir.
2. **Sadece kendi modülünüzün klasöründe çalışın.** Ortak kod `shared/`, dokümanlar `docs/<modül>/` altına. `shared/` değişikliği, onu kullanan modüllerin onayını ister.
3. **Entegrasyona izin var.** İş üç kolda yürür: entegrasyon (tasarım belgesi 9.1'deki INT testleri, tezgâhta), port (modüllerin C++ sürümleri) ve donanım (platform, tezgâh). Bir modül yine başka modülün klasöründen kod import etmez; modüller yalnızca bus üzerinden konuşur.
4. **Git e-postanız GitHub hesabınızda doğrulanmış olmalı**, yoksa commit'leriniz sayılmaz. `git config user.email` ile kontrol edin.
5. Büyük dosyaları (video, arşiv, kayıtlar) repoya koymayın, Drive'dan paylaşın. `auto-controller/ai/models/` altındaki küçük model dosyaları istisna.
6. **Topic isimleri ve mesaj alanları sadece `shared/interfaces/`'ten gelir.** Topic string'i elle yazılmaz.
7. **Testler:** modülünüzün her testi `<modül>/fixtures/<TEST-ID>/` altında (girdiler + README) ve PASS veya FAIL basar. C++ testleri `run_test <TEST-ID>` ile çalışır (her modülde bir program). Modül C++'a geçene kadar `python run_test.py <TEST-ID>` kalır ve yapabildiği yerde C++ programlarına karşı da koşar. Modül testi başka bir modüle ihtiyaç duymaz.
8. **Temiz ve okunabilir kod yazın.** Bu herkes için geçerli, kullandığınız her yapay zekâ aracı için de: önce bu dosyayı okumasını söyleyin ve yazdığını commit etmeden önce kendiniz inceleyin. Yapay zekâ araçları commit, push veya merge yapmaz: değişikliği (diff) siz okur ve kendiniz commit edersiniz.
9. **Modül Tasarım Belgesi'nden (`docs/module-design/`) kopmayın.** Kod belgeyi izler: parçalar, arayüzler, gereksinimler ve testler. İşiniz belgede olmayan bir şey gerektiriyorsa (yeni bir alan ya da topic, yeni bir sınıf, farklı bir davranış ya da parametre) tek başınıza karar vermeyin. Issue'ya yazın ve modül ekibinize söyleyin; bir arayüze ya da başka bir modüle dokunuyorsa Arif'e haber verin. Belge sonradan güncellenir.

**Temiz kod:**
- **Bir fonksiyon, bir iş.** Fonksiyon tek bir şey yapar ve adı bunu söyler. Açıklarken "ve" demeniz gerekiyorsa bölün. Kaydırmadan okunacak kadar kısa tutun.
- **Tasarım belgesinin yapısını izleyin.** Sınıf, dosya ve fonksiyon adları modülün parça tablosundan (X.5) ve arayüz tablolarından gelir. Farklı bir düzen uydurmayın; varsayılan olarak her dosyada bir sınıf.
- **İsimler anlatsın.** Yorum yerine açık isim: `p` değil `ball_position_mm`. Birim isme dahil (`tilt_x_deg`, `timeout_ms`).
- **Sihirli sayı yok.** Eşik, zaman aşımı ve kazançlar isimli sabit ya da değişken olur (varsa `shared/interfaces/`'ten); kodun ortasında çıplak sayı olmaz.
- **Kopyala-yapıştır yok.** Aynı mantık iki yerdeyse tek fonksiyon olur. Ortak yardımcılar `shared/` altına.
- **Basit tutun.** Akıllıca tek satırlıklar, derin iç içe yapı ve kullanılmayan kod olmasın. İç içe `if` yerine erken `return`.
- **Yorum "neden"i anlatır, "ne"yi değil.** Genel fonksiyonlarda tip bilgisi (Python'da type hint, TypeScript'te tipler) olsun.
- **Sadece görevin gerektirdiği şeyi değiştirin.** Issue'nuzla ilgisiz kodu yeniden biçimlendirmeyin ya da yazmayın; incelemeyi zorlaştırır.
- **İnceleyenler:** Okunması zor bir Pull Request, ne kadar iyi çalışırsa çalışsın geri çevrilir.

**C++ port kuralları, etiketler ve yapay zekâ araçları bölümü** yukarıda İngilizce olarak yer alır.

**Branch adı:** `<modül-klasörü>/<kısa-açıklama>` (ör. `glove-controller/imu-filter`).

**Akış:** `main`'i güncelle → kendi branch'ini aç → küçük ve sık commit at → push → PR aç → 1 onay al → merge.
Branch'ler en fazla birkaç gün yaşasın; her branch'te tek kişi çalışsın; ortak çalışmada commit mesajına `Co-authored-by:` ekleyin.
