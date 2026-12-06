# T04 Job Runner

Учебный проект команды **T04** по курсу SOC 3010 Operating Systems, Inha University in Tashkent. Лидер команды — **Olloer**.

| Компонент | Владелец |
| --- | --- |
| Client & Protocol | Laziza |
| CPU Scheduler | Abdurahmon |
| Worker & Limits | Olloer |
| Jobs & Recovery | Kobuljon |
| Operations & Report | Gayrat Usmonov |
| Testing & QA | Azizbek |

Laziza отвечает за серверный TCP-вход, обслуживание соединений и обработку сообщений. Olloer координирует интеграцию `server.c`. Запуск серверного процесса и завершение по `SIGTERM` требуют назначения исполнителя в отдельном Issue.

## Сборка на Ubuntu

На Ubuntu 22.04 или 24.04 достаточно пакета `build-essential`. В корне репозитория:

```sh
make
make clean
```

`make` создаёт `server`, `worker` и `client` в корне. Текущие программы — заглушки. При запуске они сообщают об отсутствии реализации и завершаются с ошибкой. `make clean` удаляет эти три файла.

Официальный `journal.h` участники получают через eClass и помещают в `src/journal.h` без изменений. Заголовок нужен для работы над восстановлением и исключён из публичного Git. Сборка каркаса работает без него.

git commit -m "hope this works" 🚀


## Работа команды

- [Порядок работы с ветками и PR](CONTRIBUTING.md)
- [Архитектура и границы компонентов](docs/architecture.md)
- [Контракт командной строки и согласование TCP-протокола](docs/protocol.md)
- [План проверок](tests/README.md)
