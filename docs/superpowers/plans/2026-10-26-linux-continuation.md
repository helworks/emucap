# Continuação do determinismo no Linux

**Objetivo:** concluir os rascunhos herdados sem repetir trabalho comprovado, e demonstrar replay determinístico de Xenia, RPCS3, Cemu, Vita3K e boot do Azahar.

**Especificação:** instruções da Helena nesta sessão e `emucap-reports/remaining-items.md`, complementadas por `emucap-always-deterministic.md` na memória da sessão anterior. Não repetível permanece aberto; relógio do host não decide resultados.

**Execução:** implementação direta no main, com agentes gpt-6.1-sol/high em diretórios exclusivos por console, conforme autorização posterior da Helena. Principal integra e faz commits; agentes não alteram Git index. Sem worktrees. Builds e emuladores em Docker, Xvfb direto, shm de 4 GiB, HOME gravável e configuração global Git isolada. Não tocar em containers damma-*; push exige autorização posterior.

## Sequência

- [x] Revisar e preservar os 11 arquivos interrompidos e os 15 commits após ff47203; aproveitar evidências existentes. Snapshot do WIP em `../evidence/continuation-linux/`.
- [x] Verificar a infraestrutura compartilhada de producer/reinício com `adapters/_common/test-producer.sh` e executar a suíte Rust inteira para estabelecer o estado atual. Suíte completa: 2094 passaram, 0 falharam, 4 ignorados; repetida no Mac após as mudanças atuais. Novo lifecycle nativo também passou no Mac.
- [x] Corrigir e validar snapshots por replay Cemu e Xenia: duas cargas e outro processo, escritas em memória, botões mantidos, continuação e rejeição explícita de divergências. Evidência das fixtures comprovada; escalonamento geral dos consoles permanece separado.
- [ ] Concluir scheduler geral Xenia: entradas guest/callbacks, quantum, waits/sinais/timers/APC, handoff CP e eventos assíncronos. Análise preservada em `../emucap-reports/xenia-scheduler-analysis.md`.
- [ ] Concluir RPCS3: validar aplicação e compilação dos hooks, investigar os gates PPU/RSX e cobrir threads/SPU antes de declarar determinismo. Comprovar boot e replay por observações de estado, RAM e imagem.
- [x] Recuperar prova de cold boot Azahar existente: três execuções de 1200 frames, RAM/imagem/ARM11 iguais, entradas e cargas entre processos. Não refazer cenário já comprovado.
- [ ] Concluir Vita3K a partir da primeira divergência documentada: corrigir a origem (tempo, seeds, escalonamento, I/O); demonstrar repetibilidade entre processos com entradas.
- [ ] Revisão independente das mudanças finais, testes direcionados dos adapters e `cargo test --locked --release --no-fail-fast` completo. Commits pequenos por caminhos explícitos, no estilo existente e com o trailer solicitado. Atualizar relatório com comandos e limitações reais. Solicitar autorização apenas para push.

## Pontos de revisão

- Load deve reproduzir todas as mutações públicas, incluindo write_memory e alterações simultâneas de botões.
- Reinício deve manter a conexão e concluir load somente após estacionar no frame restaurado; falhas não podem parecer sucesso.
- Repetição precisa usar perfis/armazenamento equivalentes e estado de GPU/CPU consistente; RAM de uma janela estática é evidência insuficiente.
- Jogos com múltiplas threads e tarefas assíncronas continuam no escopo do determinismo.
- A suíte Rust não substitui testes reais dos adapters C++.

## Registro

- Estado inicial: main 01ef292; 10 arquivos modificados e um script novo; PSoXide limpo. Referência local origin/main obsoleta (0ca77ce), sem fetch/push nesta continuação.
- Revisões somente leitura de RPCS3 e de evidências/Azahar delegadas a gpt-6.1-sol, effort high. Uma única pessoa/agente edita o repo por vez.
- Cemu concluído em d01b5f0; duas cargas, outro processo, RAM e botões mantidos verificados. Azahar já tinha evidências de três cold boots de 1200 frames; não repetir esse trabalho. Vita3K permanece aberto.
- Builds/testes transferidos para o Mac autorizado distro@192.168.15.7; servidor apenas coordena/edita. Uma tarefa pesada por vez, runner com 2 CPUs e 2 GiB (Rust usa até 2,5 GiB), Git global e HOME isolados. Não transferir mais árvores grandes sem necessidade; Mac com 13 GiB livres após arquivar e verificar nossos dumps Xenia no servidor.
- Franklin entregou lifecycle RPCS3 e deixou de editar; principal voltou a ser único editor. Scheduler geral Xenia investigado em relatório separado, ainda não implementado. Revisão Xenia savestate delegada somente leitura a gpt-6-astra, effort high.
- Xenia comprovado em b3aa1ba: digest completo detectou 24 bytes de create_time; Setup sobrescrevia a base 2024 com horário host, corrigido em bd1ebd5. Últimas provas sem tracing em xenia-mac-clock-state-fixed/cross/rejected.
- RPCS3 com Vulkan passou boot congelado e pausa confirmada usando shaders síncronos (852131840 bytes, OOM zero). Separação do lifecycle dos hooks experimentais e prova da versão exata em andamento, seguida de commit. Scheduler PPU/SPU e replay continuam abertos.
- Revisão posterior RPCS3 encontrou mutações HLE/I/O e VBlank fora da barreira upstream. Não considerar a prova da fixture confirmação de quiescência geral. Coordenador cooperativo novo tem testes nativos GREEN; integração cabe ao agente RPCS3 e continua aberta.
- Helena autorizou novamente builds no Linux e paralelismo com o Mac em 2026-10-26 22:16 BRT. Runner local linux-run.sh agora coordena automaticamente dois slots de 2 CPUs/4 GiB via flock; Mac tem um slot de 2 CPUs/2 GiB. RPCS3, Vita3K e Cemu usam a fila local; Xenia usa o Mac. Cemu implementa também registradores PPC reais em get_state.
- Limpeza Mac adicional: sete imagens de build arquivadas e verificadas por CRC/hashes/IDs antes da remoção. Docker de 19,98 para 13,99 GB; filesystem de 13 para 18 GiB livres. Snapshot de imagens no servidor em build/mac-old-console-images-20261026.tar.gz.
