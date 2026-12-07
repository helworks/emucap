# Instruction tracing com dependências registradas

Decisão aprovada por Helena em 2026-12-07: “Permitir dependências registradas (recomendado)”. Preservar workers, pilhas e scheduler; o controlador solicita avanço, sem se passar por um ator nativo. A identidade é o ator real e sua geração de nascimento, não a afinidade de CPU nem um endereço reutilizado sozinho.

O passo só termina após a execução solicitada, materialização de estado e confirmação nativa de parada. BEGIN/issue não comprova COMPLETE/retirement. Outros atores necessários podem avançar; todo avanço admitido no escopo precisa aparecer no trace. Uma relação causal exige causa observada no scheduler ou hook real, nunca inferência pela ordem de chegada.

Manter as APIs existentes: `step(unit=instructions,cpu)` chega ao wire como `step_instructions{count,cpu}`; `set_trace{enabled}` e `get_trace{count}` continuam compatíveis. O produtor atual atende no worker CPU ou GPU em entry/frame park: a autorização de execução deve devolver o turno antes de aguardar a CPU. Uma fronteira de frame durante HLE não conclui um passo de instrução pendente.

Primeiro componente independente: armazenamento tipado e limitado de observações, sem callbacks ou alocação no append. Registrar dados nativos opcionais explicitamente ausentes; a sequência local mede coleta, não autoridade causal. Sobrescrita, omissão por limite de leitura e esgotamento são visíveis. Perda de histórico não certifica o trace completo de um passo. A leitura pode alocar, mas uma falha deixa o histórico intacto.

Isso não anuncia uma nova capability por si. A integração nativa vem depois das provas de cada adapter. Cemu mantém inicialmente o perfil interpreter já qualificado; Xenia preserva JIT e precisa do PC SourceOffset real e da prova de materialização no thunk; Vita preserva Dynarmic e os atores existentes. Não há troca de arquitetura de execução.

Os codecs de replay atuais usam posições por frame. Não aceitar save ou mutação journalada numa posição entre instruções que o codec não consegue restaurar. Observação e avanço permanecem possíveis; ao voltar a uma fronteira suportada, os controles já qualificados continuam válidos. Não criar outro codec nem prometer timeline/hot reload nesta etapa.

Para expor instruction-step, exigir provas de seleção e lifecycle reais, duas CPUs/atores, HLE que bloqueia com dependências, fault, cancel/stop e teardown sem COMPLETE falso, branches/calls/returns, registros materializados, nenhuma instrução extra do alvo após a confirmação de parada e trace de dependências sem perdas ocultas. O teste do buffer verifica armazenamento; não é prova de execução do programa emulado.