#!/usr/bin/env python3
"""
HTool AI - assistente per lo sviluppo di mod ETS2.

Comandi:
    doctor        Diagnostica hardware (RAM/CPU/GPU/SSD) e consiglio di
                  quantizzazione (4bit / 8bit / fp16) per la tua macchina.
    chat          Sessione assistente specializzata in modding ETS2.
    explain-file  Spiega un file .sii/.def.
    gen-def       Genera una bozza di file .sii da una descrizione.

Backend: Unsloth (opzionale, import protetto) con modelli Qwen quantizzati.
Se Unsloth non e' installato, i comandi che richiedono il modello lo dicono
chiaramente e indicano le alternative (llama.cpp con GGUF, transformers).
Nessun download automatico di modelli senza conferma esplicita dell'utente.

Modello: --model oppure variabile d'ambiente HTOOL_MODEL.
Default: Qwen/Qwen3-8B. Modelli custom (es. varianti "Flash" quantizzate per
SSD/CPU/GPU/RAM) vanno indicati esplicitamente dall'utente se disponibili
sul proprio sistema o su Hugging Face: HTool non inventa nomi di modelli.
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
from dataclasses import dataclass

DEFAULT_MODEL = os.environ.get("HTOOL_MODEL", "Qwen/Qwen3-8B")

SYSTEM_PROMPT = """Sei l'assistente AI di HTool, specializzato nello sviluppo di mod
per Euro Truck Simulator 2 (ETS2) di SCS Software.

Competenze:
- Struttura delle mod: manifest.sii, mod_description.txt, cartelle def/,
  vehicle/, material/, model/, automat/, sound/.
- File .sii/.def: sintassi SiiNunit, unita' (unit), attributi, token,
  inclusioni @include, array con indici [].
- Definizioni veicoli e accessori: vehicle/truck/<marca.modello>/,
  accessory data, paint jobs, interior, engine, transmission, chassis.
- Errori comuni del game log: "Missing ...", token non validi, unita'
  duplicate, percorsi con backslash invece di slash.
- Blender + SCS Blender Tools: esportazione PIM/PIT, conversione, materiali.

Regole:
- Rispondi in italiano, in modo concreto e con esempi di codice .sii validi.
- Se non sei sicuro di un attributo o di un percorso, dillo chiaramente
  invece di inventarlo.
- Ricorda che i formati PMD/PMG e i settori mappa sono proprietari: per
  modificarli servono i tool ufficiali/community (SCS Blender Tools,
  SCS Workshop Uploader), non l'editing manuale dei binari.
- Non sei affiliato a SCS Software."""


# ---------------------------------------------------------------------------
# Diagnostica hardware
# ---------------------------------------------------------------------------
@dataclass
class Hardware:
    cpu_cores: int
    ram_gb: float | None
    gpu_name: str | None
    vram_gb: float | None
    disk_free_gb: float | None


def detect_hardware() -> Hardware:
    ram_gb = None
    try:
        import psutil  # opzionale ma leggero

        ram_gb = psutil.virtual_memory().total / (1024**3)
    except ImportError:
        pass

    gpu_name = None
    vram_gb = None
    nvidia_smi = shutil.which("nvidia-smi")
    if nvidia_smi:
        try:
            out = subprocess.run(
                [nvidia_smi, "--query-gpu=name,memory.total",
                 "--format=csv,noheader,nounits"],
                capture_output=True, text=True, timeout=10, check=False,
            )
            if out.returncode == 0 and out.stdout.strip():
                name, _, mem = out.stdout.strip().splitlines()[0].partition(",")
                gpu_name = name.strip()
                vram_gb = float(mem.strip()) / 1024.0
        except (OSError, ValueError, subprocess.TimeoutExpired):
            pass

    disk_free_gb = None
    try:
        disk_free_gb = shutil.disk_usage(".").free / (1024**3)
    except OSError:
        pass

    return Hardware(
        cpu_cores=os.cpu_count() or 1,
        ram_gb=ram_gb,
        gpu_name=gpu_name,
        vram_gb=vram_gb,
        disk_free_gb=disk_free_gb,
    )


def recommend_quantization(hw: Hardware) -> tuple[str, str]:
    """Restituisce (quantizzazione, motivazione) in base a VRAM/RAM."""
    if hw.vram_gb is not None:
        if hw.vram_gb >= 24:
            return "fp16 (o 8bit)", f"{hw.vram_gb:.0f} GB VRAM: modello 8B in fp16 senza problemi"
        if hw.vram_gb >= 12:
            return "8bit", f"{hw.vram_gb:.0f} GB VRAM: 8bit e' il miglior compromesso"
        if hw.vram_gb >= 6:
            return "4bit", f"{hw.vram_gb:.0f} GB VRAM: serve la quantizzazione 4bit (NF4)"
        return "4bit + offload CPU", (
            f"solo {hw.vram_gb:.0f} GB VRAM: 4bit con offload su RAM, "
            "oppure un modello piu' piccolo / GGUF via llama.cpp"
        )
    if hw.ram_gb is not None and hw.ram_gb >= 16:
        return "GGUF Q4/Q5 via llama.cpp (CPU)", (
            "nessuna GPU NVIDIA rilevata: su CPU il backend consigliato e' "
            "llama.cpp con modello GGUF quantizzato, Unsloth richiede GPU CUDA"
        )
    return "modello piccolo GGUF Q4 via llama.cpp (CPU)", (
        "RAM limitata o non rilevata: usa un modello piccolo quantizzato "
        "e chiudi le altre applicazioni pesanti"
    )


def cmd_doctor(_args: argparse.Namespace) -> int:
    hw = detect_hardware()
    print("=== HTool AI - diagnostica hardware ===")
    print(f"Sistema:      {platform.system()} {platform.release()} ({platform.machine()})")
    print(f"CPU:          {hw.cpu_cores} core logici")
    print(f"RAM:          {hw.ram_gb:.1f} GB" if hw.ram_gb else
          "RAM:          non rilevata (installa psutil: pip install psutil)")
    if hw.gpu_name:
        print(f"GPU:          {hw.gpu_name} ({hw.vram_gb:.1f} GB VRAM)")
    else:
        print("GPU:          nessuna GPU NVIDIA rilevata (nvidia-smi assente)")
    if hw.disk_free_gb is not None:
        print(f"Disco libero: {hw.disk_free_gb:.1f} GB nella cartella corrente")
        if hw.disk_free_gb < 10:
            print("              ATTENZIONE: un modello 8B quantizzato occupa 5-9 GB")

    quant, why = recommend_quantization(hw)
    print(f"\nQuantizzazione consigliata: {quant}")
    print(f"Motivo: {why}")

    try:
        import unsloth  # noqa: F401

        print("\nUnsloth: installato, backend GPU disponibile.")
    except ImportError:
        print("\nUnsloth: NON installato (opzionale e pesante).")
        print("  - Con GPU NVIDIA: pip install unsloth (vedi requirements.txt)")
        print("  - Solo CPU: usa llama.cpp con un modello GGUF quantizzato")
    print(f"\nModello configurato: {DEFAULT_MODEL} "
          "(cambialo con --model o HTOOL_MODEL)")
    return 0


# ---------------------------------------------------------------------------
# Backend modello (Unsloth opzionale, import protetto)
# ---------------------------------------------------------------------------
class BackendUnavailable(RuntimeError):
    pass


def load_model(model_name: str, quant: str):
    """Carica il modello con Unsloth. Solleva BackendUnavailable se manca."""
    try:
        from unsloth import FastLanguageModel
    except ImportError as exc:
        raise BackendUnavailable(
            "Unsloth non e' installato. Opzioni:\n"
            "  1. GPU NVIDIA: pip install unsloth  (scarica PyTorch, pesante)\n"
            "  2. Solo CPU: installa llama.cpp e usa un modello GGUF Q4/Q5\n"
            "  3. Esegui 'htool_ai.py doctor' per la diagnostica completa"
        ) from exc

    load_in_4bit = quant.startswith("4bit")
    load_in_8bit = quant.startswith("8bit")
    print(f"Caricamento {model_name} (4bit={load_in_4bit}, 8bit={load_in_8bit})...")
    print("Nota: se il modello non e' in cache, Hugging Face lo scarichera' ora.")
    model, tokenizer = FastLanguageModel.from_pretrained(
        model_name=model_name,
        max_seq_length=4096,
        load_in_4bit=load_in_4bit,
        load_in_8bit=load_in_8bit,
    )
    FastLanguageModel.for_inference(model)
    return model, tokenizer


def generate(model, tokenizer, user_text: str, max_new_tokens: int = 1024) -> str:
    messages = [
        {"role": "system", "content": SYSTEM_PROMPT},
        {"role": "user", "content": user_text},
    ]
    inputs = tokenizer.apply_chat_template(
        messages, tokenize=True, add_generation_prompt=True, return_tensors="pt"
    ).to(model.device)
    output = model.generate(
        input_ids=inputs, max_new_tokens=max_new_tokens,
        temperature=0.6, top_p=0.9, do_sample=True,
    )
    return tokenizer.decode(output[0][inputs.shape[1]:], skip_special_tokens=True)


def confirm_download(model_name: str) -> bool:
    answer = input(
        f"Il modello '{model_name}' potrebbe dover essere scaricato "
        "(diversi GB su SSD). Continuare? [s/N] "
    ).strip().lower()
    return answer in ("s", "si", "sì", "y", "yes")


def get_backend(args: argparse.Namespace):
    if not args.yes and not confirm_download(args.model):
        print("Annullato: nessun download effettuato.")
        raise SystemExit(1)
    hw = detect_hardware()
    quant, _ = recommend_quantization(hw)
    if quant.startswith("GGUF") or "llama.cpp" in quant and hw.vram_gb is None:
        raise BackendUnavailable(
            "Su questa macchina il backend consigliato e' llama.cpp (CPU), "
            "non Unsloth. Vedi 'htool_ai.py doctor'."
        )
    return load_model(args.model, quant)


# ---------------------------------------------------------------------------
# Comandi
# ---------------------------------------------------------------------------
def cmd_chat(args: argparse.Namespace) -> int:
    try:
        model, tokenizer = get_backend(args)
    except BackendUnavailable as exc:
        print(exc, file=sys.stderr)
        return 2
    print("Assistente modding ETS2 pronto. Scrivi 'esci' per terminare.\n")
    while True:
        try:
            question = input("Tu > ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            return 0
        if question.lower() in ("esci", "exit", "quit"):
            return 0
        if not question:
            continue
        print("\nHTool AI > " + generate(model, tokenizer, question) + "\n")


def cmd_explain_file(args: argparse.Namespace) -> int:
    try:
        with open(args.path, encoding="utf-8", errors="replace") as fh:
            content = fh.read()
    except OSError as exc:
        print(f"Impossibile leggere {args.path}: {exc}", file=sys.stderr)
        return 2
    if len(content) > 12000:
        content = content[:12000] + "\n[... file troncato per l'analisi ...]"
    try:
        model, tokenizer = get_backend(args)
    except BackendUnavailable as exc:
        print(exc, file=sys.stderr)
        return 2
    prompt = (
        f"Spiega questo file di mod ETS2 ({args.path}): struttura, unita', "
        f"attributi importanti, eventuali errori o valori sospetti.\n\n```\n{content}\n```"
    )
    print(generate(model, tokenizer, prompt))
    return 0


def cmd_gen_def(args: argparse.Namespace) -> int:
    try:
        model, tokenizer = get_backend(args)
    except BackendUnavailable as exc:
        print(exc, file=sys.stderr)
        return 2
    prompt = (
        "Genera una bozza di file .sii per ETS2 con questa descrizione: "
        f"\"{args.description}\". Includi SiiNunit, unita' con nome token "
        "valido (minuscole, cifre, underscore), attributi essenziali e "
        "commenti in italiano su cosa personalizzare. Segnala chiaramente "
        "i percorsi segnaposto da sostituire."
    )
    print(generate(model, tokenizer, prompt))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="htool_ai.py",
        description="Assistente AI HTool per lo sviluppo di mod ETS2",
    )
    parser.add_argument("--model", default=DEFAULT_MODEL,
                        help="nome modello Hugging Face (default: %(default)s)")
    parser.add_argument("--yes", action="store_true",
                        help="conferma in anticipo l'eventuale download del modello")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="diagnostica hardware e quantizzazione consigliata")
    sub.add_parser("chat", help="sessione assistente modding ETS2")

    p_explain = sub.add_parser("explain-file", help="spiega un file .sii/.def")
    p_explain.add_argument("path", help="percorso del file da spiegare")

    p_gen = sub.add_parser("gen-def", help="genera bozza .sii da descrizione")
    p_gen.add_argument("description", help="descrizione dell'accessorio/mod")

    args = parser.parse_args(argv)
    handlers = {
        "doctor": cmd_doctor,
        "chat": cmd_chat,
        "explain-file": cmd_explain_file,
        "gen-def": cmd_gen_def,
    }
    return handlers[args.command](args)


if __name__ == "__main__":
    raise SystemExit(main())
