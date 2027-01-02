# Project: Tanmatsu Micro-LLM Synthetic Dataset Generator

## Context
We are generating training data for a small question-answering model (`esp32-ai` architecture) that runs offline on the Tanmatsu handheld terminal (ESP32-P4).

The target model has:
- A 128-token context window.
- ASCII-only input and output.
- An asymmetric vocabulary: it reads varied user questions, but outputs ONLY words from our fixed canonical answers.

## Your Task
You will be given ONE verified fact object (`id`, `category`, `canonical_answer`).
Generate 25 diverse, realistic user questions that should be answered with that exact `canonical_answer`.

## Question Diversity Rules
1. **ASCII Only:** Use standard ASCII characters only (no smart quotes, emojis, or accented characters).
2. **Vary User Style:** Mix the 25 questions across these styles:
   - Direct questions ("what display does the tanmatsu use?")
   - Short keyword fragments ("screen resolution?", "display specs")
   - Casual / lowercase typing ("how big is the screen on this thing")
   - Minor realistic typos ("wht display does tanmatsu have", "battrey capacity")
   - Practical / maker questions ("can i connect i3c sensors?", "is the case waterproof?")
3. **Strict Scope:** Every question MUST be completely and accurately answered by the provided `canonical_answer`. Do not ask follow-up details that aren't in the answer.
4. **Output Format:** Output ONLY a JSON array of 25 strings. No markdown, no explanations.

## Input Fact
{{FACT_JSON}}
