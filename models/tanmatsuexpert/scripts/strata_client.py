"""Stdlib client for the Strata Responses API (POST /v1/responses)."""
import json, urllib.request, urllib.error

def _mock(prompt, instructions, temperature):
    # Deterministic canned replies, shaped by prompt content, for --dry-run/--mock.
    if "technical documentation parser" in instructions or "canonical_answer" in instructions:
        return json.dumps([{
            "id": "mock_soc_specs", "category": "hardware",
            "canonical_answer": "tanmatsu uses an esp32-p4 dual-core 360mhz risc-v microcontroller with 32mb of built-in psram."
        }])
    if "50 diverse questions" in prompt:
        return json.dumps([f"mock refusal question {i}?" for i in range(50)])
    return json.dumps([f"mock question {i}?" for i in range(25)])

def _extract_text(resp):
    for item in resp.get("output", []):
        if item.get("type") == "message":
            # Responses API message parts use type "output_text" (not "text").
            texts = [c.get("text", "") for c in item.get("content", [])
                     if c.get("type") in ("output_text", "text") and c.get("text")]
            if texts:
                return "".join(texts)
    if resp.get("output_text"):
        return resp["output_text"]
    raise SystemExit(f"Strata reply had no message text: {json.dumps(resp)[:2000]}")

def call(url, model, prompt, instructions, temperature=0.2, max_output_tokens=4096,
         reasoning_effort="none", mock=False, retries=3):
    if mock:
        return _mock(prompt, instructions, temperature)
    body = {
        "model": model,
        "input": prompt,
        "instructions": instructions,
        "temperature": temperature,
        "max_output_tokens": max_output_tokens,
        "reasoning": {"effort": reasoning_effort},
    }
    last_err = None
    for attempt in range(retries):
        try:
            req = urllib.request.Request(
                f"{url.rstrip('/')}/responses",
                data=json.dumps(body).encode(),
                headers={"Content-Type": "application/json"}, method="POST")
            with urllib.request.urlopen(req, timeout=600) as r:
                return _extract_text(json.loads(r.read().decode()))
        except (urllib.error.URLError, urllib.error.HTTPError) as e:
            last_err = e
            print(f"Strata attempt {attempt + 1}/{retries} failed: {e}", flush=True)
    raise SystemExit(f"Strata request failed after {retries} attempts: {last_err}")
