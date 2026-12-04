# Picking models

The assistant uses three things you can change while it runs:

| What | Where it comes from | Saved as |
|------|---------------------|----------|
| **Chat model**: answers questions | the models Ollama has pulled (`ollama list`), or the Anthropic model you set | `ollama-model` (or `model` with `--llm anthropic`) |
| **Picture model**: the image skill | files in `~/.models/sd-models` (`.gguf`, `.safetensors`, `.ckpt`) for stable-diffusion.cpp, plus the checkpoints of an AUTOMATIC1111 / Forge server if one is running | `image-model` |
| **Persona**: the system prompt | `default` or `adult` (frank, uncensored, swearing allowed) | `persona` |

A change applies from the next question or picture, the conversation so far
carries over, and it is written to `hey-computer.json`, so it is still chosen
after a restart.

## On the web page

The row of lists under the title: **Chat**, **Pictures** and **Persona**.
Opening a list asks Ollama again, so a model you have just pulled shows up
without a restart. Persona is greyed out when `--system` or `--system-file`
sets the prompt.

## By voice

| Say | It does |
|-----|---------|
| "switch the model to dolphin" | the chat model whose name best matches: `dolphin3:8b` |
| "use the qwen three abliterated model" | spoken numbers work: `huihui_ai/qwen3-abliterated:8b` |
| "switch the image model to juggernaut", "use realistic vision for pictures" | the picture model |
| "use the adult persona", "switch persona to default" | the persona |
| "what model are you using" | the chat and picture models now |
| "list the models" | every chat model Ollama has |

## No filtering in the app

The app adds no content filter of its own. Nothing checks or rewrites what
you ask, what the model replies, what is spoken or what is drawn:

- **Text**: the reply is whatever the chat model writes. The `adult` persona
  tells the model to answer plainly without moralising or disclaimers; the
  `default` persona also tells it not to refuse ordinary questions. The
  tidy-up model is told to keep explicit wording exactly as said.
- **Voice**: Piper reads the reply as written. No words are bleeped or dropped.
- **Pictures**: no negative prompt is added, and neither stable-diffusion.cpp
  nor the A1111 API runs a safety checker. What comes out depends on the
  checkpoint you pick.
- **Video**: the app doesn't make videos.

So what a reply or a picture may contain comes down to the model. Many
released models are trained to refuse some requests; "abliterated" and
"uncensored" fine-tunes have that removed. With `--llm anthropic` the
Anthropic API's own rules still apply, and the app can't change them.

You are responsible for staying within the law where you live.

## Getting uncensored models

All models live in `~/.models` (Ollama's too, through `OLLAMA_MODELS`).

**Chat** (Ollama). Pull one, then pick it from the list or say "switch the model to ...":

```powershell
ollama pull huihui_ai/qwen3-abliterated:8b    # Qwen3 8B with refusals removed
ollama pull huihui_ai/dolphin3-abliterated:8b # Dolphin 3 (Llama 3.1 8B), abliterated
ollama pull dolphin3:8b                       # Dolphin 3, uncensored fine-tune
```

`huihui_ai` on ollama.com publishes abliterated versions of most popular
models in several sizes; an 8B model at q4 needs about 6 GB of GPU memory.

**Pictures** (stable-diffusion.cpp). Download a checkpoint (`.safetensors`,
`.ckpt` or a `.gguf` conversion) and put it in `~/.models/sd-models`. It
appears in the **Pictures** list straight away. Ordinary SD 1.5 and SDXL
checkpoints get 20 steps (Turbo, Lightning, Hyper and LCM models keep
`--image-steps`), and SDXL ones (`xl` or `pony` in the name) draw at 1024
pixels. With an A1111 / Forge server running, its own checkpoints are
listed too, and the picked one is asked for with each picture.

## The HTTP API

```
GET  /api/models    {chat: {backend, current, options[]}, image: {current, shown, options[]}, persona: {current, options[], locked}}
POST /api/models    {"chat": "dolphin3:8b"} / {"image": "juggernautXL_v9.safetensors"} / {"persona": "adult"}
```

A name that matches nothing is a 400 and changes nothing.
