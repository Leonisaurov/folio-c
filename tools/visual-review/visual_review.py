#!/usr/bin/env python3
"""Sistema de revisión visual de Folio.

Registra capturas hechas por scripts/capture.sh, las deduplica por hash,
compara versiones con ImageMagick y prepara lotes de revisión para un agente
con visión (por ejemplo Junie) a través de un comando configurable.

No inventa la interfaz del agente: si no está disponible, lo declara y deja las
comprobaciones objetivas (hash, diferencia de píxeles, metadatos) hechas.

Uso:
  visual_review.py record --scenario canvas --image shot.png \
      --expected "..." --actions "..." [--state "..."]
  visual_review.py compare --scenario canvas --a baseline/x.png --b latest/y.png
  visual_review.py review --scenario canvas
  visual_review.py status

El comando del agente se configura con FOLIO_VISUAL_REVIEW_CMD, por ejemplo:
  FOLIO_VISUAL_REVIEW_CMD='mi-agente --headless --prompt {prompt} --image {image}'
"""

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VISUAL = os.path.join(ROOT, "artifacts", "visual")
MANIFEST = os.path.join(VISUAL, "manifest.json")
PROMPTS = os.path.join(ROOT, "tools", "visual-review", "prompts")


def now_iso():
    return dt.datetime.now(dt.timezone.utc).astimezone().isoformat(timespec="seconds")


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_manifest():
    if os.path.exists(MANIFEST):
        with open(MANIFEST, encoding="utf-8") as handle:
            return json.load(handle)
    return {"schema": 1, "captures": []}


def save_manifest(manifest):
    os.makedirs(VISUAL, exist_ok=True)
    tmp = MANIFEST + ".tmp"
    with open(tmp, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)
        handle.write("\n")
    os.replace(tmp, MANIFEST)


def project_version():
    try:
        with open(os.path.join(ROOT, "meson.build"), encoding="utf-8") as handle:
            for line in handle:
                if line.strip().startswith("version:"):
                    return line.split("'")[1]
    except OSError:
        pass
    return "desconocida"


def new_capture_id(scenario):
    stamp = dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%S%f")
    return f"{stamp}-{scenario}-{uuid.uuid4().hex[:8]}"


def find_reviewable_duplicates(manifest, digest):
    return [capture for capture in manifest["captures"]
            if capture.get("sha256") == digest and
            capture.get("review_status") not in ("error", "duplicada")]


def review_result(returncode, stdout, json_output_path=None, strict_json=False):
    if returncode != 0:
        return None
    if json_output_path is not None and os.path.exists(json_output_path):
        try:
            with open(json_output_path, encoding="utf-8") as handle:
                payload = json.load(handle)
        except (OSError, json.JSONDecodeError):
            return None
        result = payload.get("result") if isinstance(payload, dict) else None
        return result.strip() if isinstance(result, str) and result.strip() else None

    if not stdout.strip():
        return None
    clean_stdout = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", stdout).strip()
    try:
        payload = json.loads(clean_stdout)
    except json.JSONDecodeError:
        if strict_json:
            return None
        marker = re.search(r"(?m)^\s*TASK RESULT\s*$", clean_stdout)
        if marker is not None:
            result = clean_stdout[marker.end():].strip()
            return result or None
        return clean_stdout or None
    if not isinstance(payload, dict):
        return None
    result = payload.get("result")
    return result.strip() if isinstance(result, str) and result.strip() else None


def review_succeeded(returncode, stdout, json_output_path=None,
                      strict_json=False):
    return review_result(returncode, stdout, json_output_path,
                         strict_json) is not None


def command_record(args):
    manifest = load_manifest()
    image = os.path.abspath(args.image)
    if not os.path.exists(image):
        print(f"no existe la imagen: {image}", file=sys.stderr)
        return 2
    digest = sha256_file(image)
    duplicates = find_reviewable_duplicates(manifest, digest)
    capture_id = new_capture_id(args.scenario)
    run_dir = os.path.join(VISUAL, "runs", capture_id)
    os.makedirs(run_dir, exist_ok=True)
    target = os.path.join(run_dir, os.path.basename(image))
    with open(image, "rb") as src, open(target, "wb") as dst:
        dst.write(src.read())
    latest = os.path.join(VISUAL, "latest", args.scenario + ".png")
    os.makedirs(os.path.dirname(latest), exist_ok=True)
    with open(target, "rb") as src, open(latest, "wb") as dst:
        dst.write(src.read())

    capture = {
        "id": capture_id,
        "date": now_iso(),
        "scenario": args.scenario,
        "version": args.version or project_version(),
        "resolution": args.resolution,
        "state": args.state,
        "actions": args.actions,
        "expected": args.expected,
        "image": os.path.relpath(target, ROOT),
        "sha256": digest,
        "review_status": "duplicada" if duplicates else "pendiente",
        "duplicate_of": duplicates[0]["id"] if duplicates else None,
        "review_report": None,
    }
    manifest["captures"].append(capture)
    save_manifest(manifest)
    print(target)
    if duplicates:
        print(f"idéntica a {duplicates[0]['id']}; no hace falta revisarla otra vez",
              file=sys.stderr)
    return 0


def metric(a, b, name, normalized=False):
    """Distancia de ImageMagick para una métrica (0 = idénticas).

    Algunas métricas imprimen "absoluto (normalizado)"; normalized=True
    devuelve el valor entre paréntesis, que es comparable entre imágenes de
    distinto tamaño."""
    result = subprocess.run(
        ["magick", "compare", "-metric", name, a, b, "null:"],
        capture_output=True, text=True, check=False,
    )
    output = (result.stderr or result.stdout).strip()
    if normalized:
        match = re.search(r"\(([-0-9.eE]+)\)", output)
        if match:
            return float(match.group(1))
    try:
        return float(output.split()[0])
    except (ValueError, IndexError):
        return None


def run_compare(a, b, diff_path):
    """Devuelve las métricas objetivas y perceptuales de dos capturas."""
    result = {
        "rmse": metric(a, b, "RMSE"),
        "changed_pixels": metric(a, b, "AE"),
        "ssim_distance": metric(a, b, "SSIM", normalized=True),
        "phash_distance": metric(a, b, "PHASH"),
        "dssim_distance": metric(a, b, "DSSIM", normalized=True),
    }
    if result["changed_pixels"] is not None:
        result["changed_pixels"] = int(result["changed_pixels"])
    # Perceptual verdict: identical pixels mean identical; otherwise both
    # perceptual distances must be small (they are distances, 0 = equal).
    ssim = result["ssim_distance"]
    phash = result["phash_distance"]
    if result["rmse"] == 0:
        result["perceptually_equal"] = True
    elif ssim is not None and phash is not None:
        result["perceptually_equal"] = ssim < 0.01 and phash < 64.0
    else:
        result["perceptually_equal"] = None
    if diff_path:
        subprocess.run(["magick", "compare", a, b, diff_path], check=False,
                       capture_output=True)
    return result


def command_compare(args):
    if not os.path.exists(args.a) or not os.path.exists(args.b):
        print("faltan las imágenes a comparar", file=sys.stderr)
        return 2
    reports = os.path.join(VISUAL, "reports")
    os.makedirs(reports, exist_ok=True)
    diff_path = os.path.join(reports, f"diff-{args.scenario}.png")
    metrics = run_compare(args.a, args.b, diff_path)
    report = {
        "scenario": args.scenario,
        "a": args.a,
        "b": args.b,
        "a_sha256": sha256_file(args.a),
        "b_sha256": sha256_file(args.b),
        **metrics,
        "diff_image": os.path.relpath(diff_path, ROOT),
        "date": now_iso(),
    }
    path = os.path.join(reports, f"compare-{args.scenario}.json")
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(report, handle, indent=2)
        handle.write("\n")
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


def build_prompt(manifest, scenario, prompt_file):
    pending = [c for c in manifest["captures"]
               if c["scenario"] == scenario and c["review_status"] == "pendiente"]
    if not pending:
        return None, []
    template = open(prompt_file, encoding="utf-8").read() if os.path.exists(prompt_file) else ""
    lines = [template, "", "## Capturas del lote", ""]
    images = []
    for capture in pending:
        image = os.path.join(ROOT, capture["image"])
        images.append(image)
        lines += [
            f"### {capture['id']}",
            f"- Imagen: {capture['image']}",
            f"- Fecha: {capture['date']}",
            f"- Versión: {capture['version']}",
            f"- Resolución: {capture['resolution']}",
            f"- Estado de la app: {capture['state']}",
            f"- Acciones realizadas: {capture['actions']}",
            f"- Resultado esperado: {capture['expected']}",
            f"- SHA-256: {capture['sha256']}",
            "",
        ]
    return "\n".join(lines), images


def command_review(args):
    manifest = load_manifest()
    prompt_file = os.path.join(PROMPTS, args.prompt)
    prompt, images = build_prompt(manifest, args.scenario, prompt_file)
    os.makedirs(os.path.join(VISUAL, "reports"), exist_ok=True)
    report_path = os.path.join(VISUAL, "reports", f"review-{args.scenario}.md")
    if prompt is None:
        print("no hay capturas pendientes para ese escenario")
        return 0
    agent = os.environ.get("FOLIO_VISUAL_REVIEW_CMD")
    if not agent:
        with open(report_path, "w", encoding="utf-8") as handle:
            handle.write("# Revisión visual pendiente (sin agente con visión)\n\n")
            handle.write("No hay `FOLIO_VISUAL_REVIEW_CMD` configurado ni un agente "
                         "con visión disponible en este entorno.\n\n")
            handle.write("Se conservan las comprobaciones objetivas: ventana visible, "
                         "hash de cada captura, metadatos y comparación de píxeles "
                         "con `compare`.\n\n")
            handle.write(prompt)
        print(f"sin agente con visión; prompt guardado en {report_path}",
              file=sys.stderr)
        return 3
    image = images[0]
    json_output_path = os.path.join(
        VISUAL, "reports",
        f"review-{args.scenario}-{uuid.uuid4().hex[:8]}.json")
    command = agent.format(prompt=shlex.quote(prompt_path(prompt)),
                           image=shlex.quote(image),
                           json_output=shlex.quote(json_output_path))
    result = subprocess.run(command, shell=True, capture_output=True, text=True)
    final_result = review_result(
        result.returncode, result.stdout, json_output_path,
        strict_json="--output-format=json" in agent)
    succeeded = final_result is not None
    with open(report_path, "w", encoding="utf-8") as handle:
        handle.write(result.stdout)
        if final_result is not None:
            handle.write("\n## Resultado final\n\n" + final_result + "\n")
        if result.stderr:
            handle.write("\n## stderr\n\n```\n" + result.stderr + "\n```\n")
        if not succeeded:
            handle.write("\n## Estado de revisión\n\n"
                         "No se recibió un resultado final verificable; "
                         "esta captura no se marca como revisada.\n")
    for capture in manifest["captures"]:
        if capture["scenario"] == args.scenario and capture["review_status"] == "pendiente":
            capture["review_status"] = "revisada" if succeeded else "error"
            capture["review_report"] = os.path.relpath(report_path, ROOT)
    save_manifest(manifest)
    print(report_path)
    return 0 if succeeded else 1


def prompt_path(prompt):
    path = os.path.join(VISUAL, "reports", "pending-prompt.md")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(prompt)
    return path


def command_status(args):
    manifest = load_manifest()
    counts = {}
    for capture in manifest["captures"]:
        counts[capture["review_status"]] = counts.get(capture["review_status"], 0) + 1
    print(json.dumps({"total": len(manifest["captures"]), "por_estado": counts},
                     indent=2, ensure_ascii=False))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    record = sub.add_parser("record", help="registra una captura")
    record.add_argument("--scenario", required=True)
    record.add_argument("--image", required=True)
    record.add_argument("--expected", default="")
    record.add_argument("--actions", default="")
    record.add_argument("--state", default="")
    record.add_argument("--resolution", default="")
    record.add_argument("--version", default=None)
    record.set_defaults(func=command_record)

    compare = sub.add_parser("compare", help="compara dos capturas")
    compare.add_argument("--scenario", required=True)
    compare.add_argument("--a", required=True)
    compare.add_argument("--b", required=True)
    compare.set_defaults(func=command_compare)

    review = sub.add_parser("review", help="prepara o lanza la revisión del lote")
    review.add_argument("--scenario", required=True)
    review.add_argument("--prompt", default="junie-review.md")
    review.set_defaults(func=command_review)

    status = sub.add_parser("status", help="resumen del manifiesto")
    status.set_defaults(func=command_status)

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
