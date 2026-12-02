#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include "resposta_lcd.h" //leitura do JSON e quebra de linhas sem estourar a memoria
//tela lcd
#define lcdsda 19
#define lcdscl 18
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
//respostas maiores que RESPOSTA_MAX_CHARS (include/resposta_lcd.h) sao cortadas com "..."

unsigned long ultimaTentativaWifi = 0;
bool wifiConectado = false;

//LCD: o endereco I2C muda de modulo para modulo, entao e descoberto no setup
LiquidCrystal_I2C *lcd = nullptr;
size_t paginaInicio = 0;  //posicao no texto da primeira linha mostrada
size_t proximaPagina = 0; //posicao da pagina seguinte (0 = volta ao comeco)
unsigned long ultimaTrocaPagina = 0;

//a consulta ao servidor roda numa tarefa separada para nao travar o loop (e a parada dos servos)
//as respostas ficam em buffers de tamanho fixo (sem String do JSON inteiro), para nao estourar a memoria
SemaphoreHandle_t travaResposta;
Resposta recebida;      //preenchida pela tarefa enquanto o JSON chega
LeitorResposta leitor(recebida);
Resposta entregue;      //resposta nova esperando o loop, protegida pela trava
Resposta exibida;       //a que esta na tela (so o loop mexe nela)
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

//mostra a pagina que comeca em paginaInicio, quebrando por palavra, e guarda onde comeca a seguinte
//(acentos e Markdown ja foram tirados pelo LeitorResposta, porque o LCD nao tem esses caracteres)
void mostrarPagina() {
  size_t inicio = paginaInicio, seguinte;
  for (int l = 0; l < LCD_LINHAS; l++) {
    size_t tam = proximaLinha(exibida.texto, exibida.tamanho, inicio, LCD_COLUNAS, seguinte);
    if (lcd) {
      lcd->setCursor(0, l);
      for (size_t i = 0; i < LCD_COLUNAS; i++) lcd->write(i < tam ? (uint8_t)exibida.texto[inicio + i] : ' ');
    }
    inicio = seguinte;
  }
  while (inicio < exibida.tamanho && exibida.texto[inicio] == ' ') inicio++;
  proximaPagina = inicio < exibida.tamanho ? inicio : 0; //no fim volta para o comeco
}

//chamada no loop: troca para a resposta nova quando ela chega e passa as paginas da resposta longa
void atualizarLcd() {
  bool chegou = false;
  if (travaResposta && xSemaphoreTake(travaResposta, 0) == pdTRUE) {
    if (temRespostaNova) {
      exibida = entregue;
      temRespostaNova = false;
      chegou = true;
    }
    xSemaphoreGive(travaResposta);
  }

  if (chegou) {
    if (exibida.tamanho == 0) {
      strcpy(exibida.texto, "(sem texto)");
      exibida.tamanho = strlen(exibida.texto);
    }
    paginaInicio = 0;
    ultimaTrocaPagina = millis();
    mostrarPagina();
    return;
  }

  bool variasPaginas = paginaInicio != 0 || proximaPagina != 0;
  if (variasPaginas && millis() - ultimaTrocaPagina >= TEMPO_PAGINA) {
    paginaInicio = proximaPagina;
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
      http.useHTTP10(true); //o servidor do camera.py responde em HTTP/1.0 (sem "chunked")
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
        //le o JSON direto da conexao, um caractere por vez: so numero, data_hora e resposta
        //(ate RESPOSTA_MAX_CHARS) sao guardados, a pergunta e descartada
        leitor.reiniciar();
        auto *stream = http.getStreamPtr();
        int faltam = http.getSize(); //-1 se o servidor nao mandar Content-Length
        unsigned long inicio = millis();
        while (faltam != 0 && millis() - inicio < TIMEOUT_HTTP) {
          int disponivel = stream->available();
          if (disponivel <= 0) {
            if (!stream->connected()) break;
            vTaskDelay(1);
            continue;
          }
          while (disponivel-- > 0 && faltam != 0) {
            leitor.ler((char)stream->read());
            if (faltam > 0) faltam--;
          }
        }

        if (!leitor.completa()) {
          Serial.println("Resposta do servidor incompleta ou sem os campos numero/resposta");
        } else {
          String chave = String(recebida.numero) + "|" + recebida.dataHora;
          if (chave != ultimaChave) {
            ultimaChave = chave;
            Serial.printf("Resposta %ld%s: %s\n", recebida.numero,
                          recebida.cortada ? " (cortada para caber na memoria)" : "", recebida.texto);
            xSemaphoreTake(travaResposta, portMAX_DELAY);
            entregue = recebida;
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

// ================= WiFi =================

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

//reconecta sem travar o loop, para nao atrasar a troca de paginas do LCD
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

void setup() {
  Serial.begin(115200);

  iniciarLcd();
  lcdMostrar("Conectando WiFi", WIFI_SSID);
  conectarWifi();
  iniciarRespostas();
}

void loop() {
  verificarWifi();
  atualizarLcd();
  delay(10);
}
