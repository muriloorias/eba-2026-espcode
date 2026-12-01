#include <Arduino.h>
#include <WiFi.h>
#include <ESP32Servo.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include "resposta_lcd.h"
//servos
#define direito 13
#define esquerdo 14
//sensores de proximidade
#define trigfront 32  
#define echofront 35
//atras
#define trigback 25
#define echoback 26
//tela lcd
#define lcdsda 19
#define lcdscl 18
//led rgb 
#define red 21
#define green 27
#define blue 15
//mpu 6050
#define mpuscl 23
#define mpusda 22
//wifi: configuracoes ficam em include/rede.h (copie de include/rede.exemplo.h)
#if __has_include("rede.h")
#include "rede.h"
#else
#error "Crie include/rede.h copiando include/rede.exemplo.h e preencha com a sua rede"
#endif

//camera (repositorio camera-eba): o camera.py serve as respostas em
//GET http://CAMERA_HOST:CAMERA_PORTA/resposta/ultima (PORTA_RESPOSTAS no camera.py)
#ifndef CAMERA_HOST
#warning "Defina CAMERA_HOST (IP do PC que roda o camera.py) em include/rede.h"
#define CAMERA_HOST "192.168.0.100"
#endif
#ifndef CAMERA_PORTA
#define CAMERA_PORTA 7050
#endif
#define CAMERA_CAMINHO "/resposta/ultima"
#define CAMERA_INTERVALO 1500  //de quanto em quanto tempo pergunta se ha resposta nova (ms)
#define CAMERA_TIMEOUT 1500    //tempo maximo esperando a camera responder (ms)

//tela LCD 16x2 com modulo I2C (PCF8574)
#define LCD_COLUNAS 16
#define LCD_LINHAS 2
#define LCD_TEMPO_INICIO 3000 //primeira tela da resposta fica parada esse tempo (ms)
#define LCD_TEMPO_LINHA 1800  //depois a resposta sobe uma linha a cada LCD_TEMPO_LINHA (ms)
#define LCD_TEMPO_FIM 4000    //no fim espera esse tempo e volta ao comeco da resposta (ms)

//servos de rotacao continua: 90 = parado, 0 e 180 = velocidade maxima em sentidos opostos
//como os servos ficam espelhados no chassi, um gira ao contrario do outro para andar reto
#define PARADO 90
#define VELOCIDADE 90 //0 a 90

//controle pelo teclado (WASD): cada letra move o robo por TEMPO_TECLA ms e ele para sozinho
//segurando a tecla, a repeticao automatica do teclado renova o tempo e o robo continua andando
#define TEMPO_TECLA 600 //cobre a pausa antes da repeticao automatica comecar (ms)
#define DURACAO_PADRAO TEMPO_TECLA
#define DURACAO_MAXIMA 5000 //nenhum movimento passa deste tempo (ms)

Servo servoDireito;
Servo servoEsquerdo;

unsigned long ultimaTentativaWifi = 0;
bool wifiConectado = false;
bool emMovimento = false;
unsigned long inicioMovimento = 0;
unsigned long duracaoMovimento = 0;

//LCD e respostas da camera
LiquidCrystal_I2C *lcd = nullptr;
//"recebida" e preenchida enquanto o JSON chega; so vira "exibida" se for uma resposta nova
//(variaveis globais: os ~1,2 KB de cada uma nao ficam na pilha nem fragmentam a memoria)
Resposta recebida;
Resposta exibida;
LeitorResposta leitor(recebida);
bool temResposta = false;
bool cameraOnline = false;
unsigned long ultimaBusca = 0;
size_t lcdInicio = 0;              //posicao no texto da linha de cima da tela
unsigned long lcdUltimaTroca = 0;
unsigned long lcdEspera = 0;        //tempo ate a proxima troca de tela (ms)

void conectarWifi() {
  Serial.print("Conectando ao WiFi ");
  Serial.print(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_SENHA, WIFI_CANAL);

  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < WIFI_TIMEOUT) {
    delay(250);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(" conectado!");
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(" falhou, tentando de novo mais tarde");
  }
  wifiConectado = WiFi.status() == WL_CONNECTED;
  ultimaTentativaWifi = millis();
}

//reconecta sem travar o loop, para nao atrasar a parada dos movimentos
void verificarWifi() {
  bool conectado = WiFi.status() == WL_CONNECTED;
  if (conectado && !wifiConectado) {
    Serial.print("WiFi conectado, IP: ");
    Serial.println(WiFi.localIP());
  } else if (!conectado && wifiConectado) {
    Serial.println("WiFi desconectado");
  }
  wifiConectado = conectado;

  if (!conectado && millis() - ultimaTentativaWifi > WIFI_RECONEXAO) {
    Serial.println("Tentando reconectar ao WiFi...");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_SENHA, WIFI_CANAL);
    ultimaTentativaWifi = millis();
  }
}

void parar() {
  servoDireito.write(PARADO);
  servoEsquerdo.write(PARADO);
  emMovimento = false;
}

//liga os servos e marca quando o movimento deve acabar (no maximo DURACAO_MAXIMA)
void mover(int velDireito, int velEsquerdo, unsigned long duracao) {
  if (duracao == 0) return;
  servoDireito.write(PARADO + velDireito);
  servoEsquerdo.write(PARADO + velEsquerdo);
  inicioMovimento = millis();
  duracaoMovimento = min(duracao, (unsigned long)DURACAO_MAXIMA);
  emMovimento = true;
}

//chamada no loop: para os servos quando o tempo do movimento acaba
void verificarMovimento() {
  if (emMovimento && millis() - inicioMovimento >= duracaoMovimento) {
    parar();
    Serial.println("movimento terminou");
  }
}

void frente(unsigned long duracao = DURACAO_PADRAO) {
  mover(-VELOCIDADE, VELOCIDADE, duracao);
}

void atras(unsigned long duracao = DURACAO_PADRAO) {
  mover(VELOCIDADE, -VELOCIDADE, duracao);
}

//gira no proprio eixo: as duas rodas no mesmo sentido de rotacao
void esquerda(unsigned long duracao = DURACAO_PADRAO) {
  mover(-VELOCIDADE, -VELOCIDADE, duracao);
}

void direita(unsigned long duracao = DURACAO_PADRAO) {
  mover(VELOCIDADE, VELOCIDADE, duracao);
}

//---------------- tela LCD ----------------

//procura o modulo I2C do LCD (0x27 e 0x3F sao os mais comuns) e configura a tela
void iniciarLcd() {
  Wire.begin(lcdsda, lcdscl);
  const uint8_t enderecos[] = {0x27, 0x3F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,
                               0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E};
  for (uint8_t endereco : enderecos) {
    Wire.beginTransmission(endereco);
    if (Wire.endTransmission() == 0) {
      lcd = new LiquidCrystal_I2C(endereco, LCD_COLUNAS, LCD_LINHAS);
      lcd->init();
      lcd->backlight();
      Serial.printf("LCD encontrado no endereco 0x%02X\n", endereco);
      return;
    }
  }
  Serial.println("LCD nao encontrado (SDA 19 / SCL 18): as respostas so aparecem no Serial");
}

//escreve uma linha inteira, completando com espacos (sem lcd->clear(), que pisca a tela)
void lcdLinha(uint8_t linha, const char *texto, size_t tamanho) {
  if (!lcd) return;
  lcd->setCursor(0, linha);
  for (size_t i = 0; i < LCD_COLUNAS; i++) lcd->write(i < tamanho ? (uint8_t)texto[i] : ' ');
}

void lcdMensagem(const char *linha1, const char *linha2) {
  lcdLinha(0, linha1, strlen(linha1));
  lcdLinha(1, linha2, strlen(linha2));
}

//mostra as duas linhas da resposta que comecam em "inicio" e diz onde comeca a seguinte
size_t lcdMostrarResposta(size_t inicio, bool &acabou) {
  size_t ini1 = inicio, seg1, ini2, seg2;
  size_t tam1 = proximaLinha(exibida.texto, exibida.tamanho, ini1, LCD_COLUNAS, seg1);
  ini2 = seg1;
  size_t tam2 = proximaLinha(exibida.texto, exibida.tamanho, ini2, LCD_COLUNAS, seg2);
  lcdLinha(0, exibida.texto + ini1, tam1);
  lcdLinha(1, exibida.texto + ini2, tam2);
  acabou = seg2 >= exibida.tamanho;
  return seg1;
}

//chamada no loop: rola a resposta uma linha por vez e recomeca quando chega ao fim
void atualizarLcd() {
  if (!temResposta || millis() - lcdUltimaTroca < lcdEspera) return;
  bool primeiraTela = lcdInicio == 0;
  bool acabou;
  size_t seguinte = lcdMostrarResposta(lcdInicio, acabou);
  lcdUltimaTroca = millis();
  if (acabou && primeiraTela) {
    lcdEspera = UINT32_MAX; //cabe inteira na tela: fica parada ate chegar outra resposta
  } else if (acabou) {
    lcdInicio = 0;          //mostrou o fim: espera e volta ao comeco
    lcdEspera = LCD_TEMPO_FIM;
  } else {
    lcdInicio = seguinte;   //sobe uma linha
    lcdEspera = primeiraTela ? LCD_TEMPO_INICIO : LCD_TEMPO_LINHA;
  }
}

//---------------- respostas da camera ----------------

//le GET /resposta/ultima do camera.py direto da conexao (sem carregar o JSON inteiro)
//e, se for uma resposta nova, mostra no LCD
void buscarResposta() {
  WiFiClient cliente;
  HTTPClient http;
  http.setConnectTimeout(CAMERA_TIMEOUT);
  http.setTimeout(CAMERA_TIMEOUT);
  http.useHTTP10(true); //o camera.py responde em HTTP/1.0, sem "chunked"
  if (!http.begin(cliente, CAMERA_HOST, CAMERA_PORTA, CAMERA_CAMINHO)) return;

  int status = http.GET();
  bool online = status > 0;
  if (online != cameraOnline) {
    Serial.println(online ? "Camera conectada" : "Camera fora do ar (" CAMERA_HOST ")");
    cameraOnline = online;
    if (!temResposta) lcdMensagem("Eba 2026", online ? "Faca a pergunta" : "Sem camera");
  }
  if (status != HTTP_CODE_OK) { //404 = a camera ainda nao tem respostas
    http.end();
    return;
  }

  leitor.reiniciar();
  auto *stream = http.getStreamPtr();
  int faltam = http.getSize(); //-1 se a camera nao mandar Content-Length
  unsigned long inicio = millis();
  while (faltam != 0 && millis() - inicio < CAMERA_TIMEOUT * 2) {
    int disponivel = stream->available();
    if (disponivel <= 0) {
      if (!stream->connected()) break;
      delay(1);
      continue;
    }
    while (disponivel-- > 0 && faltam != 0) {
      leitor.ler((char)stream->read());
      if (faltam > 0) faltam--;
    }
  }
  http.end();

  if (!leitor.completa() || (temResposta && recebida.mesmaQue(exibida))) return;

  exibida = recebida;
  temResposta = true;
  lcdInicio = 0;
  lcdEspera = 0; //mostra ja no proximo atualizarLcd()
  Serial.printf("Resposta %ld da camera (%u caracteres%s):\n", exibida.numero,
                (unsigned)exibida.tamanho, exibida.cortada ? ", cortada" : "");
  Serial.println(exibida.texto);
}

//so procura respostas quando o robo esta parado e ninguem esta digitando,
//para a espera da rede nao atrasar a parada dos servos
void verificarCamera() {
  if (!wifiConectado || emMovimento || Serial.available()) return;
  if (millis() - ultimaBusca < CAMERA_INTERVALO) return;
  buscarResposta();
  ultimaBusca = millis();
}

//le o teclado pelo serial. so vale UMA letra por vez: w, a, s, d (move), x ou espaco (para)
//qualquer outra coisa (varias letras de uma vez, numeros, texto colado) e descartada sem mover o robo
//segurando a tecla, o teclado repete a letra sozinho e o robo continua andando
void lerTeclado() {
  if (!Serial.available()) return;
  delay(5); //espera chegar tudo que foi enviado junto, para detectar mais de uma letra

  int quantidade = 0;
  char tecla = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') continue; //Enter nao conta
    quantidade++;
    tecla = tolower(c);
  }
  if (quantidade == 0) return;
  if (quantidade > 1) {
    Serial.println("entrada ignorada: envie uma letra por vez (w, a, s, d ou x)");
    return;
  }

  //so avisa no serial quando muda de direcao, para nao encher a tela com a repeticao da tecla
  static char ultimaTecla = 0;
  bool novo = tecla != ultimaTecla || !emMovimento;
  switch (tecla) {
    case 'w': frente();   if (novo) Serial.println("frente");   break;
    case 's': atras();    if (novo) Serial.println("atras");    break;
    case 'a': esquerda(); if (novo) Serial.println("esquerda"); break;
    case 'd': direita();  if (novo) Serial.println("direita");  break;
    case 'x':
    case ' ': parar();    Serial.println("parado");             break;
    default:
      Serial.println("comando invalido: use w, a, s, d ou x");
      return;
  }
  ultimaTecla = tecla;
}

void setup() {
  Serial.begin(115200);

  servoDireito.setPeriodHertz(50);
  servoEsquerdo.setPeriodHertz(50);
  servoDireito.attach(direito, 500, 2400);
  servoEsquerdo.attach(esquerdo, 500, 2400);
  parar();

  pinMode(trigfront, OUTPUT);
  pinMode(echofront, INPUT);
  pinMode(trigback, OUTPUT);
  pinMode(echoback, INPUT);

  iniciarLcd();
  lcdMensagem("Eba 2026", "Conectando WiFi");
  conectarWifi();
  lcdMensagem("Eba 2026", wifiConectado ? "Procurando cam." : "Sem WiFi");

  Serial.println("Controle pelo teclado, uma letra por vez: W = frente, S = atras, A = esquerda, D = direita, X = parar");
  Serial.println("Segure a tecla para continuar andando; solte e o robo para sozinho. Mais de uma letra junta e ignorado");
}

void loop() {
  verificarWifi();
  verificarMovimento();
  lerTeclado();
  verificarCamera();
  atualizarLcd();
}
