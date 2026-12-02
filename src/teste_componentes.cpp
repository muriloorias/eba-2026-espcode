// Teste de bancada da tela LCD do robo
// Pinos iguais aos de src/main.cpp
//
// Compilar e gravar:  pio run -e teste -t upload
// Monitor serial:     pio device monitor -e teste   (115200 baud)
//
// Ao ligar, roda o teste do LCD. Aperte Enter no monitor serial para repetir.

#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ---------- pinos (copiados de src/main.cpp) ----------
//servos (so para segurar em LOW e as rodas nao girarem)
#define direito 14
#define esquerdo 15
//tela lcd
#define lcdsda 32
#define lcdscl 33

// ---------- ajustes do teste ----------
#define LCD_COLUNAS 16
#define LCD_LINHAS 2
#define MAX_DISPOSITIVOS_I2C 8 //mais que isso no mesmo barramento = barramento com ruido

LiquidCrystal_I2C *lcd = nullptr;
bool lcdOk = false;

// ================= utilidades =================

void titulo(const char *nome) {
  Serial.println();
  Serial.println("========================================");
  Serial.print("  TESTE: ");
  Serial.println(nome);
  Serial.println("========================================");
}

// escreve duas linhas no LCD (se ele existir); o texto e cortado na largura da tela
void lcdMostrar(const String &linha1, const String &linha2 = "") {
  if (!lcdOk) return;
  lcd->clear();
  lcd->setCursor(0, 0);
  lcd->print(linha1.substring(0, LCD_COLUNAS));
  lcd->setCursor(0, 1);
  lcd->print(linha2.substring(0, LCD_COLUNAS));
}

// procura dispositivos no barramento I2C do LCD e devolve o endereco do LCD (0 = nao achou)
uint8_t escanearI2C() {
  Serial.println("Escaneando I2C do LCD (SDA 19 / SCL 18)...");
  int encontrados = 0;
  uint8_t lcdAchado = 0;
  for (uint8_t end = 1; end < 127; end++) {
    Wire.beginTransmission(end);
    if (Wire.endTransmission() == 0) {
      encontrados++;
      if (encontrados > MAX_DISPOSITIVOS_I2C) continue; //nao enche o log com lixo
      Serial.printf("  dispositivo em 0x%02X", end);
      if (end >= 0x20 && end <= 0x27) Serial.print("  (provavel LCD PCF8574)");
      else if (end >= 0x38 && end <= 0x3F) Serial.print("  (provavel LCD PCF8574A)");
      Serial.println();
      // guarda o endereco com cara de modulo de LCD (0x27 e 0x3F sao os mais comuns)
      bool pareceLcd = (end >= 0x20 && end <= 0x27) || (end >= 0x38 && end <= 0x3F);
      if (pareceLcd && (lcdAchado == 0 || end == 0x27 || end == 0x3F)) lcdAchado = end;
    }
  }
  if (encontrados == 0) {
    Serial.println("  NENHUM dispositivo encontrado. Confira fios, alimentacao e pull-ups.");
  } else if (encontrados > MAX_DISPOSITIVOS_I2C) {
    // um barramento normal tem 1 a 3 dispositivos; dezenas de respostas = ruido
    Serial.printf("  FALHOU: %d enderecos responderam. Isso e ruido, nao dispositivos de verdade.\n", encontrados);
    Serial.println("  Confira: GND comum, VCC do modulo, SDA/SCL nos pinos certos e resistores de pull-up.");
    lcdAchado = 0;
  }
  return lcdAchado;
}

// procura o LCD e configura (so na primeira vez que achar)
void iniciarLcd() {
  if (lcdOk) return;
  uint8_t enderecoLcd = escanearI2C();
  if (enderecoLcd == 0) return;
  lcd = new LiquidCrystal_I2C(enderecoLcd, LCD_COLUNAS, LCD_LINHAS);
  lcd->init();
  lcd->backlight();
  lcdOk = true;
  Serial.printf("LCD configurado no endereco 0x%02X\n", enderecoLcd);
}

// ================= teste =================

void testeLcd() {
  titulo("Tela LCD");
  iniciarLcd();
  if (!lcdOk) {
    Serial.println("FALHOU: nenhum modulo LCD I2C encontrado em SDA 19 / SCL 18.");
    return;
  }

  Serial.println("Escrevendo texto nas duas linhas...");
  lcdMostrar("Teste do LCD", "Linha 2 ok");
  delay(1500);

  Serial.println("Acendendo todos os pixels (confira se nao ha blocos falhando)...");
  lcd->clear();
  for (int l = 0; l < LCD_LINHAS; l++) {
    lcd->setCursor(0, l);
    for (int c = 0; c < LCD_COLUNAS; c++) lcd->write(0xFF);
  }
  delay(1500);

  Serial.println("Piscando a luz de fundo 3x...");
  for (int i = 0; i < 3; i++) {
    lcd->noBacklight();
    delay(300);
    lcd->backlight();
    delay(300);
  }

  Serial.println("Contagem de 0 a 9 (confira se os numeros mudam)...");
  for (int i = 0; i <= 9; i++) {
    lcdMostrar("Contagem:", String(i));
    delay(250);
  }

  lcdMostrar("LCD OK!");
  Serial.println("OK: confira visualmente. Se a tela acende mas nao mostra texto, ajuste o contraste (potenciometro azul atras do modulo).");
}

// ================= setup / loop =================

void setup() {
  // segura os pinos dos servos em LOW (sem pulso = servo parado)
  pinMode(direito, OUTPUT);
  pinMode(esquerdo, OUTPUT);
  digitalWrite(direito, LOW);
  digitalWrite(esquerdo, LOW);

  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("##### TESTE DA TELA LCD #####");

  Wire.begin(lcdsda, lcdscl);
  Wire.setTimeOut(20);

  testeLcd();
  Serial.println("Aperte Enter para repetir o teste.");
}

void loop() {
  if (!Serial.available()) return;
  delay(20);
  while (Serial.available()) Serial.read(); //descarta a linha digitada
  testeLcd();
  Serial.println("Aperte Enter para repetir o teste.");
}
