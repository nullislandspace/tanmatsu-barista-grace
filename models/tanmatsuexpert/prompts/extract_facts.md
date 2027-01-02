You are a technical documentation parser. Read the provided Tanmatsu documentation file and extract every distinct hardware, software, pinout, and operational fact into a JSON array.

Rules:
1. Each JSON object must have:
   - "id": a short snake_case identifier (e.g., "display_specs", "lora_frequency")
   - "category": one of ["hardware", "radio", "expansion", "power", "software", "open_source"]
   - "canonical_answer": a concise, factual answer (1 to 2 short sentences max).
2. Write "canonical_answer" in plain, lowercase ASCII text. Use minimal punctuation (periods, commas, question marks, hyphens, slashes).
3. Copy all numbers, units, part numbers, and pin names verbatim from the text. Do not round or guess.
4. Keep the vocabulary simple and consistent across answers so a tiny microcontroller model can learn it easily.
5. Output ONLY valid JSON. Do not include markdown fences or commentary.

Example format:
[
  {
    "id": "soc_specs",
    "category": "hardware",
    "canonical_answer": "tanmatsu uses an esp32-p4 dual-core 360mhz risc-v microcontroller with 32mb of built-in psram."
  }
]
