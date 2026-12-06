package sysstat

import "testing"

// the lines are from a real Ollama 0.40 (llama.cpp's runner) log
func TestAILine(t *testing.T) {
	var ai LocalAI
	if !aiLine("slot print_timing: id  0 | task 1207 | prompt processing, n_tokens =   1024, progress = 0.38, t =   7.25 s / 141.31 tokens per second", &ai) ||
		ai.Phase != AIPrompt || ai.Prog != 38 || ai.PPS != 141.31 {
		t.Fatalf("prompt: %+v", ai)
	}
	if !aiLine("slot print_timing: id  0 | task 1207 | n_gen =    133, tg =   3.90 t/s, tg_3s =   3.83 t/s", &ai) ||
		ai.Phase != AIGen || ai.Gen != 133 || ai.TPS != 3.83 {
		t.Fatalf("gen: %+v", ai)
	}
	if !aiLine("slot print_timing: id  0 | task 9 | n_gen =     12, tg =  41.50 t/s", &ai) || ai.TPS != 41.5 {
		t.Fatalf("gen without tg_3s: %+v", ai)
	}
	if aiLine("slot print_timing: id  0 | task 0 | prompt eval time =   56670.63 ms /  2732 tokens (   20.74 ms per token,    48.21 tokens per second)", &ai) || ai.Last != 0 {
		t.Fatalf("prompt eval is not the answer's speed: %+v", ai)
	}
	if aiLine("slot print_timing: id  0 | task 0 |        eval time =  330303.68 ms /  1200 tokens (  275.48 ms per token,     3.63 tokens per second)", &ai) ||
		ai.Last != 3.63 || ai.LastToks != 1200 || ai.Phase != AIIdle {
		t.Fatalf("eval: %+v", ai)
	}
	for l, want := range map[string]bool{
		`[GIN] 2026/11/29 - 00:07:08 | 200 |     7m0s |      172.30.5.1 | POST     "/api/chat"`:         true,
		`[GIN] 2026/11/29 - 00:07:08 | 200 |   1.2s |      127.0.0.1 | POST     "/v1/chat/completions"`: true,
		`[GIN] 2026/11/29 - 00:08:45 | 200 |  65.352µs |      172.30.5.1 | GET      "/api/ps"`:          false,
		`[GIN] 2026/11/29 - 00:08:45 | 200 |  65.352µs |      172.30.5.1 | POST     "/api/show"`:        false,
	} {
		if isRequest(l) != want {
			t.Errorf("isRequest(%q) = %v", l, !want)
		}
	}
}
