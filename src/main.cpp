#include <Arduino.h>
#include <WiFi.h>
#include <ESP32Servo.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <vector>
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
#ifndef RESPOSTAS_IP
#error "Adicione RESPOSTAS_IP e RESPOSTAS_PORTA no include/rede.h (veja include/rede.exemplo.h)"
#endif

//respostas da IA: o ESP32 pergunta ao PC de tempos em tempos e mostra a resposta nova no LCD
#define RESPOSTAS_CAMINHO "/resposta/ultima" //devolve so a resposta mais recente
#define INTERVALO_CONSULTA 2000 //intervalo entre as consultas ao servidor (ms)
#define TIMEOUT_HTTP 3000       //tempo maximo esperando o servidor (ms)
#define LCD_COLUNAS 16
#define LCD_LINHAS 2
#define TEMPO_PAGINA 2500 //resposta maior que a tela e mostrada em partes, cada uma por este tempo (ms)
#define MAX_LINHAS_RESPOSTA 60 //respostas maiores que isso sao cortadas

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

//LCD: o endereco I2C muda de modulo para modulo, entao e descoberto no setup
LiquidCrystal_I2C *lcd = nullptr;
std::vector<String> linhasResposta; //resposta atual ja quebrada em linhas do tamanho da tela
size_t paginaAtual = 0;
unsigned long ultimaTrocaPagina = 0;

//a consulta ao servidor roda numa tarefa separada para nao travar o loop (e a parada dos servos)
//ela entrega a resposta nova por estas variaveis, protegidas pela trava
SemaphoreHandle_t travaResposta;
String respostaRecebida;
bool temRespostaNova = false;

// ================= LCD =================

//procura um modulo de LCD I2C (PCF8574: 0x20-0x27, PCF8574A: 0x38-0x3F); 0 = nao achou
uint8_t acharLcd() {
  for (uint8_t end = 0x20; end <= 0x3F; end++) {
    if (end > 0x27 && end < 0x38) continue;
    Wire.beginTransmission(end);
    if (Wire.endTransmission() == 0) return end;
  }
  return 0;
}

void iniciarLcd() {
  Wire.begin(lcdsda, lcdscl);
  Wire.setTimeOut(20);
  uint8_t endereco = acharLcd();
  if (endereco == 0) {
    Serial.println("LCD nao encontrado (SDA 19 / SCL 18), as respostas so vao aparecer no serial");
    return;
  }
  lcd = new LiquidCrystal_I2C(endereco, LCD_COLUNAS, LCD_LINHAS);
  lcd->init();
  lcd->backlight();
  Serial.printf("LCD encontrado no endereco 0x%02X\n", endereco);
}

//escreve as duas linhas completando com espacos (sem clear(), para a tela nao piscar)
void lcdMostrar(const String &linha1, const String &linha2 = "") {
  if (!lcd) return;
  const String *linhas[LCD_LINHAS] = {&linha1, &linha2};
  for (int l = 0; l < LCD_LINHAS; l++) {
    String texto = linhas[l]->substring(0, LCD_COLUNAS);
    while (texto.length() < LCD_COLUNAS) texto += ' ';
    lcd->setCursor(0, l);
    lcd->print(texto);
  }
}

//o LCD so tem letras sem acento: troca a, e, c com acento etc. pela letra simples
//e descarta o que nao da para mostrar (emoji, simbolos)
String paraAscii(const char *texto) {
  //caracteres U+00C0 a U+00FF (bytes 0xC3 0x80 a 0xC3 0xBF em UTF-8)
  static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPs"
                               "aaaaaaaceeeeiiiidnooooo/ouuuuypy";
  String saida;
  const uint8_t *p = (const uint8_t *)texto;
  while (*p) {
    uint8_t c = *p;
    if (c < 0x80) {
      saida += (c == '\n' || c == '\r' || c == '\t') ? ' ' : (char)c;
      p++;
      continue;
    }
    int tamanho = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (c == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
      saida += latin1[p[1] - 0x80];
    } else if (c == 0xC2 && (p[1] == 0xBA || p[1] == 0xAA)) {
      saida += p[1] == 0xBA ? 'o' : 'a'; //o e a ordinais
    } else if (c == 0xC2 && p[1] == 0xB0) {
      saida += (char)0xDF; //simbolo de grau na tabela do LCD
    } else if (c == 0xE2 && p[1] == 0x80) {
      if (p[2] == 0x98 || p[2] == 0x99) saida += '\'';
      else if (p[2] == 0x9C || p[2] == 0x9D) saida += '"';
      else if (p[2] == 0x93 || p[2] == 0x94) saida += '-';
      else if (p[2] == 0xA6) saida += "...";
    }
    //avanca o caractere inteiro, sem passar do fim se o texto estiver cortado
    for (int i = 0; i < tamanho && *p; i++) p++;
  }
  return saida;
}

//quebra o texto em linhas do tamanho da tela sem cortar palavras
//(so corta palavra que sozinha nao cabe numa linha)
std::vector<String> quebrarLinhas(const String &texto) {
  std::vector<String> linhas;
  String linha;
  int i = 0;
  int n = texto.length();
  while (i < n && linhas.size() < MAX_LINHAS_RESPOSTA) {
    while (i < n && texto[i] == ' ') i++;
    int fim = i;
    while (fim < n && texto[fim] != ' ') fim++;
    String palavra = texto.substring(i, fim);
    i = fim;
    if (palavra.length() == 0) break;

    while (palavra.length() > LCD_COLUNAS) {
      if (linha.length() > 0) {
        linhas.push_back(linha);
        linha = "";
      }
      linhas.push_back(palavra.substring(0, LCD_COLUNAS));
      palavra = palavra.substring(LCD_COLUNAS);
    }
    if (palavra.length() == 0) continue;

    if (linha.length() == 0) {
      linha = palavra;
    } else if (linha.length() + 1 + palavra.length() <= LCD_COLUNAS) {
      linha += ' ';
      linha += palavra;
    } else {
      linhas.push_back(linha);
      linha = palavra;
    }
  }
  if (linha.length() > 0 && linhas.size() < MAX_LINHAS_RESPOSTA) linhas.push_back(linha);
  return linhas;
}

void mostrarPagina() {
  size_t primeira = paginaAtual * LCD_LINHAS;
  String l1 = primeira < linhasResposta.size() ? linhasResposta[primeira] : "";
  String l2 = primeira + 1 < linhasResposta.size() ? linhasResposta[primeira + 1] : "";
  lcdMostrar(l1, l2);
}

//chamada no loop: troca para a resposta nova quando ela chega e passa as paginas da resposta longa
void atualizarLcd() {
  String nova;
  bool chegou = false;
  if (travaResposta && xSemaphoreTake(travaResposta, 0) == pdTRUE) {
    if (temRespostaNova) {
      nova = respostaRecebida;
      temRespostaNova = false;
      chegou = true;
    }
    xSemaphoreGive(travaResposta);
  }

  if (chegou) {
    linhasResposta = quebrarLinhas(nova);
    if (linhasResposta.empty()) linhasResposta.push_back("(sem texto)");
    paginaAtual = 0;
    ultimaTrocaPagina = millis();
    mostrarPagina();
    return;
  }

  size_t paginas = (linhasResposta.size() + LCD_LINHAS - 1) / LCD_LINHAS;
  if (paginas > 1 && millis() - ultimaTrocaPagina >= TEMPO_PAGINA) {
    paginaAtual = (paginaAtual + 1) % paginas; //no fim volta para o comeco
    ultimaTrocaPagina = millis();
    mostrarPagina();
  }
}

// ================= respostas da IA =================

//tarefa que roda sozinha: consulta o servidor e avisa o loop quando chega uma resposta nova
void tarefaRespostas(void *) {
  String url = String("http://") + RESPOSTAS_IP + ":" + RESPOSTAS_PORTA + RESPOSTAS_CAMINHO;
  Serial.print("Buscando respostas em ");
  Serial.println(url);

  //numero + data_hora identificam a resposta; a data evita confundir quando o servidor
  //reinicia e a numeracao volta para 1
  String ultimaChave;
  int ultimoCodigo = 0;

  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      HTTPClient http;
      http.setConnectTimeout(TIMEOUT_HTTP);
      http.setTimeout(TIMEOUT_HTTP);
      http.begin(url);
      int codigo = http.GET();

      //so avisa no serial quando o estado muda, para nao repetir a mesma mensagem a cada consulta
      if (codigo != ultimoCodigo) {
        if (codigo == 404) Serial.println("Servidor no ar, ainda sem respostas");
        else if (codigo < 0) Serial.printf("Servidor de respostas inacessivel: %s\n", http.errorToString(codigo).c_str());
        else if (codigo != 200) Serial.printf("Servidor de respostas devolveu HTTP %d\n", codigo);
        ultimoCodigo = codigo;
      }

      if (codigo == 200) {
        JsonDocument doc;
        DeserializationError erro = deserializeJson(doc, http.getString());
        if (erro) {
          Serial.printf("Resposta do servidor nao e JSON valido: %s\n", erro.c_str());
        } else {
          long numero = doc["numero"] | -1L;
          String chave = String(numero) + "|" + (doc["data_hora"] | "");
          if (chave != ultimaChave) {
            ultimaChave = chave;
            const char *resposta = doc["resposta"] | "";
            Serial.printf("Resposta %ld: %s\n", numero, resposta);
            String texto = paraAscii(resposta);
            xSemaphoreTake(travaResposta, portMAX_DELAY);
            respostaRecebida = texto;
            temRespostaNova = true;
            xSemaphoreGive(travaResposta);
          }
        }
      }
      http.end();
    }
    vTaskDelay(pdMS_TO_TICKS(INTERVALO_CONSULTA));
  }
}

void iniciarRespostas() {
  if (strcmp(RESPOSTAS_IP, "IP_DO_PC") == 0) {
    Serial.println("Configure RESPOSTAS_IP no include/rede.h com o IP do PC para receber as respostas");
    lcdMostrar("Configure o IP", "em rede.h");
    return;
  }
  travaResposta = xSemaphoreCreateMutex();
  lcdMostrar("Aguardando", "resposta da IA");
  //nucleo 0, junto com o WiFi; o loop do Arduino fica no nucleo 1
  xTaskCreatePinnedToCore(tarefaRespostas, "respostas", 8192, nullptr, 1, nullptr, 0);
}

// ================= WiFi e movimento =================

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
  lcdMostrar("Conectando WiFi", WIFI_SSID);
  conectarWifi();
  iniciarRespostas();

  Serial.println("Controle pelo teclado, uma letra por vez: W = frente, S = atras, A = esquerda, D = direita, X = parar");
  Serial.println("Segure a tecla para continuar andando; solte e o robo para sozinho. Mais de uma letra junta e ignorado");
}

void loop() {
  verificarWifi();
  verificarMovimento();
  lerTeclado();
  atualizarLcd();
}
