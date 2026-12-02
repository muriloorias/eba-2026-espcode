# Agrinho Eba 2026: firmware do robô (ESP32)

Este é o firmware do robô do projeto Agrinho Eba 2026, um robô inspirado no TARS, de *Interestelar*, que funciona como assistente controlado por inteligência artificial e demonstra conceitos físicos como torque e equilíbrio.

## Por que ele é importante

O firmware é o "corpo" do robô. É ele que roda no ESP32 e lida com o mundo físico: lê os sensores, aciona os motores e, futuramente, a tela, o microfone e o som. É aqui que os conceitos de torque e equilíbrio aparecem na prática: o robô mede a própria inclinação e usa a força dos motores para se manter nivelado. Sem ele, a inteligência da API não teria como se mover nem interagir.

## O que faz hoje

- Lê a inclinação nos eixos X e Y com o sensor MPU6050 (I2C nos pinos 25 e 33).
- Liga os motores (pinos 4, 5, 18 e 19) até o robô ficar nivelado e desliga quando ele está dentro da margem de tolerância.
- Mostra os ângulos no Monitor Serial (115200 baud).

## Controle pelo teclado (WASD)

Tanto o `src/main.cpp` (robô real) quanto o `src/main_wokwi.cpp` (simulador) são controlados pelo teclado, pelo Monitor Serial:

- Uma letra por vez: `W` (frente), `S` (trás), `A` (gira para a esquerda) ou `D` (gira para a direita). Cada letra move o robô por 600 ms e ele para sozinho; segurando a tecla ele continua andando.
- `X` (ou espaço) para na hora.
- Qualquer outra coisa é ignorada e não move o robô: várias letras juntas (`wwasd`), números (`w2000`) ou texto colado.

Use o `pio device monitor`, que envia cada tecla assim que ela é apertada.

## Respostas da câmera no LCD

O `src/main.cpp` mostra na tela LCD 16x2 (I2C, SDA 19 / SCL 18) a resposta da IA que o `camera.py` do repositório [camera-eba](https://github.com/muriloorias/camera-eba) recebeu:

1. No `include/rede.h`, preencha `RESPOSTAS_IP` com o IP do PC que roda o `camera.py` (veja o `include/rede.exemplo.h`). A porta é a 7050, igual ao `PORTA_RESPOSTAS` do `camera.py`. Libere essa porta no firewall do Windows.
2. Uma tarefa separada (núcleo 0) lê `GET /resposta/ultima` a cada 2 s, sem travar o loop nem a parada dos servos. Quando chega uma resposta nova (outro `numero` ou `data_hora`), ela aparece na tela.
3. Resposta maior que a tela é mostrada em páginas de 2 linhas, com quebra por palavra, cada uma por 2,5 s. No fim volta ao começo, até chegar a próxima.

Respostas longas não estouram a memória: o JSON é lido direto da conexão, a pergunta é descartada e a resposta é guardada em um buffer fixo de até 1.200 caracteres (o resto vira `...`). Acentos são trocados por letras sem acento e o Markdown (`**`, `#`) é removido, porque o LCD não tem esses caracteres. A conversão fica em `include/resposta_lcd.h`.

## Simulação no Wokwi

```bash
pio run -e wokwi
```

Abra o `diagram.json` com a extensão do Wokwi no VS Code e inicie a simulação. Para segurar as teclas, rode em outro terminal:

```bash
pio device monitor -e wokwi
```

Ele se conecta à serial do simulador pela porta 4000 (configurada no `wokwi.toml`). No monitor do próprio Wokwi também dá para digitar a letra e apertar Enter. Ao ligar, o robô mostra no Serial se conectou ao WiFi e se há internet de verdade.

## Tecnologias

- ESP32 (placa DOIT DevKit V1), framework Arduino
- PlatformIO
- Bibliotecas Adafruit MPU6050 e Adafruit BMP280

## Como gravar no ESP32

Com o PlatformIO instalado (por exemplo, a extensão do VS Code):

```bash
pio run --target upload
pio device monitor
```

## Repositórios do projeto

- **eba-2026-espcode** (este): o corpo do robô.
- [agrinho-eba-2026-api](https://github.com/muriloorias/agrinho-eba-2026-api): a API de IA, que é a inteligência do robô.
