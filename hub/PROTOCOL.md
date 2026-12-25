# Hub messages between the Pi and the Cardputer

The Cardputer's side is `esp32_marauder/AskScreen.cpp`, and `neural_hub/simulator.py`
is a small model of it for the hub's tests.

Both directions use the existing 115200 8N1 USB serial port and framing.

## Cardputer to Pi

One line per key press or form:

```
@MARAUDER:{"protocol":1,"event":"hub","op":"ask","k":"<key>","text":"is anything following me?"}
```

`k` is the key from the last `state` message. The hub ignores any message except
`hello` without it. Marauder prints network names on this same port, so a crafted
name could otherwise pass for a key press. Never print the key anywhere else.

| `op` | Fields | Meaning |
|---|---|---|
| `hello` | | Ask for `state`. Sent at start and when the screen opens |
| `ask` | `text` (500 characters), `screen` | A question, and which screen it came from |
| `approve`, `deny` | `id` | The answer to an `approve` message |
| `cancel` | | Stop the running job |
| `allow` | `network` as shown in `state`, `mine`; optional `checks`, `skip`, `range`; for a visit also `by`, `how`, `hours` | Record permission for this network |
| `forget` | | End this network's permission, keep its results |
| `erase` | | Delete this network's permission, checks and reports |
| `check` | `profile`: `devices`, `ports` or `services` | Check this network. The key press is the approval |
| `finish` | | Finish reports that were waiting for the internet |
| `item` | `n` | One result of the last report in full |
| `new` | | Start a new conversation |

## Pi to Cardputer

A message is JSON, then Base64, split over one or more command lines of at most
240 bytes including the line ending:

```
hub <number> <part> <parts> <base64>
```

`part` counts from 0. Join the Base64 of all parts, then decode. Drop a message if
its number changes or a part is missing. Answer every line, once it's stored:

```
@MARAUDER:{"protocol":1,"command":"hub","status":"success"}
```

A line it can't store gets `"status":"error"` with a `code`: `OUT_OF_ORDER`,
`INVALID_ARG`, `NO_MEMORY` or `ARGS_REQUIRED`.

The Pi waits up to 3 seconds for that before it gives up. The longest message is
6,000 Base64 characters. All text is plain ASCII.

| `t` | Fields | Show |
|---|---|---|
| `state` | `k`, `ai`, `network`, `range`, `permission` (`""`, `mine`, `visit`), `ends`, `date`, `busy`, `waiting` | Status. `ai` is what to call the model: `Claude` or `The AI`. Show `date` on the visit form: a Pi has no clock battery, so its date can be wrong until it's been online |
| `step` | `text` | Progress |
| `approve` | `id`, `title`, `lines`, `why` | The approval screen. Mark `why` as the model's words |
| `expired` | `id` | Close that approval screen |
| `answer` | `text`, `menu` | The answer, and a menu item to offer if not empty |
| `report` | `scan`, `network`, `devices`, `note`, `by`, `waiting`, `items` (`level`, `title`, `ip`, `port`) | Ranked results. Always show `note` |
| `item` | `n`, `level`, `title`, `ip`, `port`, `text` | One result |
| `error` | `text` | A message |
| `idle` | | The job has ended |

`level` is `fix_first`, `fix_soon`, `check`, `ok`, or `found` when the model hasn't
ranked the results. `menu` is `patrol`, `wifi_devices`, `bluetooth_devices`,
`deauth_alarm`, `alerts` or `my_network`.

An approval lapses after 2 minutes. Enter must send the `id` that is on the
screen, and only after the whole message has been shown.
