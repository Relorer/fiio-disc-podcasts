# fiio-disc-podcasts

[photo.jpg](preview/photo.jpg)

![Приложение на FiiO Snowsky Disc](preview/photo.jpg)

[English](README.md) · **Русский**

Приложение для подкастов на FiiO Snowsky Disc. Ищет подкасты по названию или RSS-ссылке, сохраняет подписки и скачивает выпуски по Wi-Fi. Скачанное можно слушать в штатном плеере из папки `Podcasts` в корне карты.

## Установка на прошивку 2.73

1. Скачайте `fiio-disc-podcasts.zip` из [последнего релиза](https://github.com/Relorer/fiio-disc-podcasts/releases/latest) и распакуйте архив.
2. Подключите карту microSD к компьютеру. Если в корне карты нет папки `apps`, создайте её. При обновлении перенесите старую папку `apps/fiio-disc-podcasts` в резервную копию за пределами `apps`.
3. Скопируйте распакованную папку `fiio-disc-podcasts` в `apps`. На карте должен появиться файл `apps/fiio-disc-podcasts/app.json`. Чтобы сохранить подписки и настройки, скопируйте папку `data` из резервной копии в новую папку приложения.
4. Вставьте карту в плеер. В штатном файловом браузере откройте `apps/fiio-disc-podcasts/app.json`. Прошивка зарегистрирует и запустит **Podcasts**.
5. Для поиска и загрузки подключите плеер к Wi-Fi в настройках прошивки.

[Скриншоты](README.md#screenshots) · [Сборка и выпуск релиза](GUIDE.md)

Для обновления RSS-лент и очереди загрузок использованы идеи из [AntennaPod](https://github.com/AntennaPod/AntennaPod).
