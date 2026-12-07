# CPU Tracing — 7 de dezembro de 2026

Xbox 360, Wii U e Vita passaram na rodada de execução, save/load e replay do Demo Disc, com os binários e perfis registrados nas evidências. O passo por instrução está em integração privada; ainda não foi validado no Demo Disc nem anunciado como suporte público.

| Plataforma | Resultado desta rodada | Binário SHA-256 |
| --- | --- | --- |
| Xbox 360 | 145/145 verificações; duas restaurações e restauração em outro processo, com continuação equivalente | `d778b3bc83367251ddc5f7e8040885aac5c780b94f5ae96cb587afb25f4cc5b3` |
| Wii U | 130/130 verificações; boot e menu, CPU, memória e imagem equivalentes após restauração | `13c21e71169b1a9b80c24aca5f6beb49a19b0116932c4f505d9f01645ce77b4e` |
| Vita | 6 restaurações e 6 pontos de continuação equivalentes; identidade do executável conferida em 12 observações | `66918d65c184a40eda9039a2a96bcda7883eb62946336495edae905862211da0` |

Esses resultados valem para os artefatos e perfis testados. Não demonstram suporte geral aos consoles, timeline completa, execução de código alterado ou hot reload. No teste wire da Vita, o processo de infraestrutura foi encerrado intencionalmente após as observações pausadas; isso não foi contado como conclusão do programa emulado.

## Trabalho do Claude

O modelo confirmado foi `claude-fable-5-2`, esforço high. As propostas foram revisadas antes da integração:

- PS2: escrita vazia recusada antes de chegar ao PINE; 77 testes aprovados.
- PSP: distinção entre parada pendente e execução, preservando a parada nas buscas de memória; 145 testes aprovados.
- PS1: decodificação correta de caminhos JSON e recusa de caminhos ambíguos; helper aprovado com ASan e UBSan. Não houve novo build nativo de Mednafen.

Os bridges PS2 e PSP foram compilados em release e instalados com backup dos anteriores. A checagem inicial usou incorretamente `--help` como sucesso de saída 0; os programas não oferecem essa opção e retornam 2 com o uso. A verificação corrigida confirmou esse comportamento e a recusa de porta inválida.

## Próximo incremento

Helena aprovou manter os workers e o scheduler existentes e permitir que dependências necessárias avancem durante um passo por instrução, registrando os atores envolvidos. A implementação precisa provar a contagem de instruções da CPU escolhida, a identidade e geração de cada ator e a parada efetiva antes de responder.

A estrutura de armazenamento do trace já está publicada em https://github.com/helworks/emucap/tree/codex/instruction-trace-storage-20261207. A integração dos três consoles continua privada. Os testes de componentes usam partes nativas e fixtures identificadas; não substituem a execução do Demo Disc.

A revisão do controlador compartilhado encontrou dois problemas no protótipo: interrupção tratada como posição pronta para outra instrução e perda da parada quando a montagem da resposta falha. Ambos estão sendo corrigidos antes da integração. O cancelamento também precisa retirar apenas a autorização do próprio pedido, inclusive quando coincide com sua preparação.

## Limitações conhecidas

- Xenia: a formatação de certos erros nativos de reinício ainda pode alocar antes do rollback do ambiente; essa falha de alocação não foi coberta pela qualificação.
- Wii U e Vita: um reinício que falha após criar seu diretório pode impedir a repetição com o mesmo nome. A recuperação dessa tentativa permanece pendente.
- Os formatos atuais de replay não oferecem validação geral de identidade de conteúdo, build e perfil antes da restauração.
- Nenhuma porcentagem nem flag pública de tracing foi elevada por esta rodada.

Recibo consolidado local: `C:\temp\helworks-cpu-tracing-round-closeout-20261207.json`.

Recibo consolidado no Linux: `/home/helena/dev/helworks-emu/evidence/resume-20261206/cpu-tracing-round-closeout-20261207.json`.
