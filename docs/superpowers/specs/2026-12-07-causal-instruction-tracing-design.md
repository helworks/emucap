# Instruction tracing com depend?ncias registradas

Decis?o aprovada por Helena em 2026-12-07: "Permitir depend?ncias registradas (recomendado)". Preservar workers, pilhas e scheduler; o controller solicita avan?o, nunca impersona um ator nativo. Identidade ? o ator real e sua gera??o de nascimento, n?o afinidade de CPU nem endere?o reutilizado sozinho.

O passo s? termina ap?s a execu??o solicitada, materializa??o de estado e ACK nativo de parada. BEGIN/issue n?o comprova COMPLETE/retirement. Outros atores necess?rios podem avan?ar; todo avan?o admitido no escopo precisa aparecer no trace. Edge causal exige causa observada no scheduler/hook real, nunca infer?ncia por ordem de chegada.

Manter as APIs existentes: step(unit=instructions,cpu) chega ao wire como step_instructions{count,cpu}; set_trace{enabled} e get_trace{count} continuam compat?veis. O produtor atual atende no worker CPU ou GPU em entry/frame park: a concess?o deve ser deferida, devolvendo o turno antes de aguardar CPU. Uma fronteira de frame durante HLE n?o conclui um passo de instru??o pendente.

Primeiro componente independente: armazenamento tipado e limitado de observa??es, sem callbacks ou aloca??o no append. Registrar dados nativos opcionais explicitamente ausentes; sequ?ncia local mede coleta, n?o autoridade causal. Sobrescrita, omiss?o por limite de leitura e esgotamento s?o vis?veis. Perda de hist?rico n?o certifica o trace completo de um passo. A leitura pode alocar, mas uma falha deixa o hist?rico intacto.

Isso n?o anuncia uma nova capability por si. Integra??o nativa vem depois de provas por adapter. Cemu mant?m inicialmente o perfil interpreter j? qualificado; Xenia preserva JIT e precisa PC SourceOffset real e prova da materializa??o no thunk; Vita preserva Dynarmic/atores existentes. Sem troca de arquitetura de execu??o.

Os codecs de replay atuais s?o posicionados por frame. N?o aceitar save ou muta??o journalada num corte entre instru??es que o codec n?o consegue restaurar. Observa??o e avan?o permanecem poss?veis; ao voltar a uma fronteira suportada, os controles j? qualificados continuam v?lidos. N?o criar novo codec ou prometer timeline/hot reload nesta etapa.

Provas exigidas para expor instruction-step: sele??o/lifecycle reais, duas CPUs/atores, HLE que bloqueia com depend?ncias, fault, cancel/stop e teardown sem COMPLETE falso, branches/calls/returns, registros materializados, nenhuma instru??o extra do alvo ap?s ACK, trace de depend?ncias sem perdas ocultas. O teste do buffer ? apenas armazenamento e nunca ? contado como prova Guest.
