"""Write test framework skeletons from the knowledge base into a project.

The skeletons come from the kb_tf_files collection, installed by the
test_framework_* templates (knowledge_base/templates/test_frameworks/).

    python3 -m quanta_synapse.knowledge_base stacks
    python3 -m quanta_synapse.knowledge_base scaffold python ./my_project --variant standard
"""

import os
import re

STACKS = "kb_tf_languages"
FILES = "kb_tf_files"
STEPS = "kb_tf_steps"


class ScaffoldError(Exception):
    pass


def project_names(name):
    """snake_case, PascalCase and UPPER_CASE forms for the template placeholders."""
    snake = re.sub(r"[^a-z0-9]+", "_", str(name).strip().lower()).strip("_")
    if not snake:
        raise ScaffoldError(f"Cannot derive a project name from {name!r}")
    if not snake[0].isalpha():
        snake = "p_" + snake
    pascal = "".join(part.capitalize() for part in snake.split("_") if part)
    return {"{{project}}": snake, "{{Project}}": pascal, "{{PROJECT}}": snake.upper()}


def render(text, names):
    for placeholder, value in names.items():
        text = text.replace(placeholder, value)
    return text


def safe_relative_path(path):
    """Reject paths that could escape the destination directory."""
    if not path or os.path.isabs(path) or path.startswith(("/", "\\")):
        raise ScaffoldError(f"Refusing absolute or empty path {path!r}")
    parts = re.split(r"[\\/]+", path)
    if any(p in ("", ".", "..") for p in parts) or ":" in parts[0]:
        raise ScaffoldError(f"Refusing unsafe path {path!r}")
    return os.path.join(*parts)


def list_stacks(kb):
    rows = kb.client.select(STACKS)
    return sorted(rows, key=lambda r: (r.get("language", ""), int(r.get("sort_order") or 0)))


def get_stack(kb, language, variant):
    rows = kb.client.select(STACKS, {"language": language, "variant": variant})
    if not rows:
        available = ", ".join(f"{r['language']}/{r['variant']}" for r in list_stacks(kb)) or "none"
        raise ScaffoldError(f"No test framework stack {language}/{variant} in the knowledge base "
                            f"(available: {available}). Install the templates with "
                            "scripts/install_test_framework_kb.sh.")
    return rows[0]


def get_steps(kb, language, variant):
    rows = kb.client.select(STEPS, {"language": [language, "*"], "variant": [variant, "*"]})
    return sorted(rows, key=lambda r: (r.get("language") != "*", int(r.get("step") or 0)))


def scaffold(kb, language, dest, variant="standard", project=None, force=False, dry_run=False):
    """Write the skeleton files of language/variant into dest.

    Returns {"stack": row, "files": [paths], "names": placeholders}. Nothing is
    written if any target file exists and force is False.
    """
    stack = get_stack(kb, language, variant)
    rows = kb.client.select(FILES, {"language": language, "variant": variant})
    if not rows:
        raise ScaffoldError(f"Stack {language}/{variant} has no files")
    rows.sort(key=lambda r: int(r.get("sort_order") or 0))
    dest = os.path.abspath(dest)
    names = project_names(project or os.path.basename(dest.rstrip(os.sep)))

    planned = []
    for row in rows:
        rel = safe_relative_path(render(row["path"], names))
        target = os.path.join(dest, rel)
        if os.path.commonpath([dest, os.path.abspath(target)]) != dest:
            raise ScaffoldError(f"Refusing path outside the destination: {row['path']!r}")
        planned.append((rel, target, render(row.get("skeleton", ""), names)))

    existing = [rel for rel, target, _ in planned if os.path.exists(target)]
    if existing and not force:
        raise ScaffoldError("These files already exist (use --force to overwrite): " + ", ".join(existing))

    if not dry_run:
        for rel, target, content in planned:
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with open(target, "w", encoding="utf-8", newline="") as f:
                f.write(content)
    return {"stack": stack, "files": [rel for rel, _, _ in planned], "names": names}
