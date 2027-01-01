# Vindu

[English](README.md) | **Русский**

**Приложения Windows 10 Mobile на Android, без самой Windows 10 Mobile.** Vindu (по-норвежски «окно») – это
[Megler](https://github.com/Computershik73/megler-w10m) наоборот: собственный ARM-код приложения выполняется прямо на процессоре телефона вместе
с теми библиотеками Windows, для которых оно написано, а Vindu заменяет то, что под ними: ядро NT, оконную систему и драйверы. Windows не
загружается, и на процессоре с поддержкой 32-битного ARM ничего не эмулируется. На той же основе должны появиться Windows Phone 8.1 и 7.x.

**Состояние на 01.01.2027: приложения показывают свои экраны.** XAML-приложения запускаются, рисуют, прокручиваются, принимают касания и ввод текста
на двух телефонах: новом (Android 16, Snapdragon 8 Gen 2, около секунды до первой картинки) и старом (BlackBerry DTEK50, Android 6, от 13 секунд для
большого приложения). Есть звук и сеть (HTTP, HTTPS, сокеты). Что именно и где проверено, написано в [docs/STATUS.md](docs/STATUS.md) (на английском).

Пока нет: веб-страниц внутри приложений (WebView) и входа через них, AAC и H.264, приложений Windows Phone 8.1 и 7.x.

| | |
|---|---|
| `core/nt/` | слой NT: память, образы PE, потоки, ожидания, файлы, реестр, исключения, системные вызовы (C++, ассемблер ARM) |
| `converter/` | делает APK из .appx или .appxbundle, на телефоне и на ПК (Java 8, больше ничего не нужно) |
| `android/` | приложение для Android: библиотека приложений Windows, установка, проверка телефона; заготовка для каждого превращённого приложения |
| `guest/` | собственные библиотеки Vindu для Windows: оконная система (`minuser`), службы и классы оболочки (`vindurt`), звуковое устройство (`mmdevapi`) и прочее (C, C++; MSVC для ARM) |
| `tests/win/` | маленькие программы для Windows на ARM, которые проверяют ядро |
| `tools/` | сборка, запуск под qemu-arm, создание системной папки, разбор библиотек Windows |

Как всё устроено, описано в [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) (на английском).

## Как поставить на телефон

Нужен Android 5 или новее и процессор, который ещё выполняет 32-битный код ARM.

1. Соберите `Vindu-<версия>.apk` (см. ниже) и установите. Что появилось в каждой версии, написано в [выпусках](../../releases).
2. Сделайте на ПК `vindu-system.zip` из своих пакетов Windows 10 Mobile (см. ниже), скопируйте на телефон и выберите в меню Vindu, пункт «Системные файлы Windows». На телефоне они займут около 500 МБ.
3. Дайте Vindu файл `.appx` или `.appxbundle` для ARM: она превратит его в приложение Android и установит.

Новая версия ставится поверх старой, приложения остаются. Вместе с ней сделайте заново и `vindu-system.zip`: в нём лежат собственные библиотеки Vindu.

## Файлы Microsoft

Их нет ни в исходном коде, ни в `Vindu-<версия>.apk`. `tools/make-root.py` и `tools/registry.py` собирают системную папку из **ваших собственных**
пакетов Windows 10 Mobile (файлы `.cab` обновления), и результат остаётся у вас. То же относится к сборке `-personal.apk`, в которой эти файлы внутри.

## Сборка

Git Bash в Windows, Android NDK r21e, build-tools 29.0.3, платформа android-30, JDK 8, Visual Studio 2022 с инструментами 14.44 для ARM,
WSL с qemu-user, 7-Zip.

```
python tools/make-root.py <папка с файлами .cab> build/root combase.dll windows.globalization.dll windows.web.dll modernapiexthost.dll rpcss.dll
python tools/registry.py <папка с файлами .cab> build/root
python -I tools/frameworks.py build/frameworks <папка с пакетами библиотек .appx>
bash tools/build-guest.sh
python tools/image.py --packed build/vindu-system.zip build/root=Windows,registry.txt build/frameworks
bash tools/build-core.sh
bash tools/build-tests.sh
bash tools/run.sh build/tests/hello.exe      # правильный ответ 5
bash tools/check.sh                          # все тесты, у каждого свой правильный ответ
bash tools/build-android.sh                  # build/Vindu-<версия>.apk, без системных файлов
SYSTEM=build/vindu-system.zip bash tools/build-android.sh   # build/Vindu-<версия>-personal.apk, с ними: только для вас
```
