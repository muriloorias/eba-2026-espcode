// Teste de bancada dos componentes do robo (LCD, LED RGB, servos, MPU6050 e BMP280)
// Pinos iguais aos de src/main.cpp
//
// Compilar e gravar:  pio run -e teste -t upload
// Monitor serial:     pio device monitor -e teste   (115200 baud)
//
// Ao ligar, mostra um menu no monitor serial. Digite o numero do teste e aperte Enter;
// cada componente e testado separadamente.
// ATENCAO: o teste dos servos gira as rodas. Deixe o robo suspenso (rodas fora da mesa).

#include <Arduino.h>
#include <Wire.h>
#include <ESP32Servo.h>
#include <LiquidCrystal_I2C.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_BMP280.h>

// ---------- pinos (copiados de src/main.cpp) ----------
//servos
#define direito 14
#define esquerdo 15
//tela lcd
#define lcdsda 19
#define lcdscl 18
//led rgb
#define red 21
#define green 27
#define blue 26
//mpu 6050
#define mpuscl 23
#define mpusda 22

// ---------- ajustes do teste ----------
#define LCD_COLUNAS 16
#define LCD_LINHAS 2
#define LED_ANODO_COMUM false //true se o LED RGB tiver o pino comum ligado no 3.3V
#define PARADO 90             //servo de rotacao continua: 90 = parado
#define VEL_TESTE 45          //velocidade usada no teste (0 a 90), metade da maxima
#define TEMPO_SERVO 1500      //tempo de cada movimento do teste dos servos (ms)
#define MAX_DISPOSITIVOS_I2C 8 //mais que isso no mesmo barramento = barramento com ruido

// LCD no barramento I2C 0 (Wire) e MPU6050/BMP280 no barramento I2C 1 (Wire1),
// porque cada um esta em um par de pinos diferente
LiquidCrystal_I2C *lcd = nullptr;
Adafruit_MPU6050 mpu;
Adafruit_BMP280 bmp(&Wire1);
Servo servoDireito;
Servo servoEsquerdo;

bool lcdOk = false;
bool mpuOk = false;
bool bmpOk = false;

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

// procura dispositivos em um barramento I2C e devolve quantos achou
int escanearI2C(TwoWire &barramento, const char *nome, uint8_t *enderecoLcd = nullptr) {
  Serial.print("Escaneando I2C ");
  Serial.print(nome);
  Serial.println("...");
  int encontrados = 0;
  uint8_t lcdAchado = 0;
  for (uint8_t end = 1; end < 127; end++) {
    barramento.beginTransmission(end);
    if (barramento.endTransmission() == 0) {
      encontrados++;
      if (encontrados > MAX_DISPOSITIVOS_I2C) continue; //nao enche o log com lixo
      Serial.printf("  dispositivo em 0x%02X", end);
      if (end >= 0x20 && end <= 0x27) Serial.print("  (provavel LCD PCF8574)");
      else if (end >= 0x38 && end <= 0x3F) Serial.print("  (provavel LCD PCF8574A)");
      else if (end == 0x68 || end == 0x69) Serial.print("  (provavel MPU6050)");
      else if (end == 0x76 || end == 0x77) Serial.print("  (provavel BMP280)");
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
  if (enderecoLcd) *enderecoLcd = lcdAchado;
  return encontrados;
}

void ledCor(bool r, bool g, bool b) {
  digitalWrite(red, r != LED_ANODO_COMUM);
  digitalWrite(green, g != LED_ANODO_COMUM);
  digitalWrite(blue, b != LED_ANODO_COMUM);
}

void ligarServos() {
  servoDireito.setPeriodHertz(50);
  servoEsquerdo.setPeriodHertz(50);
  servoDireito.attach(direito, 500, 2400);
  servoEsquerdo.attach(esquerdo, 500, 2400);
}

// sem pulso de controle o servo de rotacao continua fica parado
void desligarServos() {
  servoDireito.detach();
  servoEsquerdo.detach();
  pinMode(direito, OUTPUT);
  pinMode(esquerdo, OUTPUT);
  digitalWrite(direito, LOW);
  digitalWrite(esquerdo, LOW);
}

void servos(int velDireito, int velEsquerdo) {
  servoDireito.write(PARADO + velDireito);
  servoEsquerdo.write(PARADO + velEsquerdo);
}

// ================= testes =================

// procura o LCD no barramento dele e configura (so na primeira vez que achar)
void iniciarLcd() {
  if (lcdOk) return;
  uint8_t enderecoLcd = 0;
  escanearI2C(Wire, "do LCD (SDA 19 / SCL 18)", &enderecoLcd);
  if (enderecoLcd == 0) return;
  lcd = new LiquidCrystal_I2C(enderecoLcd, LCD_COLUNAS, LCD_LINHAS);
  lcd->init();
  lcd->backlight();
  lcdOk = true;
  Serial.printf("LCD configurado no endereco 0x%02X\n", enderecoLcd);
}

void testeI2CLcd() {
  titulo("Barramento I2C do LCD");
  uint8_t enderecoLcd = 0;
  escanearI2C(Wire, "do LCD (SDA 19 / SCL 18)", &enderecoLcd);
}

void testeI2CMpu() {
  titulo("Barramento I2C do MPU6050");
  escanearI2C(Wire1, "do MPU6050 (SDA 22 / SCL 23)");
}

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

void testeLed() { 
  titulo("LED RGB");

  struct Cor { const char *nome; bool r, g, b; };
  const Cor cores[] = {
    {"vermelho", 1, 0, 0}, {"verde", 0, 1, 0},   {"azul", 0, 0, 1},
    {"amarelo", 1, 1, 0},  {"ciano", 0, 1, 1},   {"magenta", 1, 0, 1},
    {"branco", 1, 1, 1},   {"apagado", 0, 0, 0},
  };

  for (const Cor &cor : cores) {
    Serial.print("  cor: ");
    Serial.println(cor.nome);
    lcdMostrar("LED RGB", cor.nome);
    ledCor(cor.r, cor.g, cor.b);
    delay(800);
  }
  Serial.println("OK: confira se cada cor apareceu. Se as cores vierem invertidas, mude LED_ANODO_COMUM.");
}

void testeServos() {
  titulo("Micro servos (rotacao continua)");
  Serial.println("ATENCAO: as rodas vao girar! Comecando em 2 segundos...");
  lcdMostrar("Servos", "rodas vao girar!");
  delay(2000);
  ligarServos();

  struct Passo { const char *nome; int dir, esq; };
  // mesmos sentidos do main.cpp: os servos sao espelhados no chassi
  const Passo passos[] = {
    {"direito frente", -VEL_TESTE, 0},
    {"direito tras", VEL_TESTE, 0},
    {"esquerdo frente", 0, VEL_TESTE},
    {"esquerdo tras", 0, -VEL_TESTE},
    {"os dois frente", -VEL_TESTE, VEL_TESTE},
    {"os dois tras", VEL_TESTE, -VEL_TESTE},
    {"girar esquerda", -VEL_TESTE, -VEL_TESTE},
    {"girar direita", VEL_TESTE, VEL_TESTE},
  };

  for (const Passo &p : passos) {
    Serial.print("  ");
    Serial.println(p.nome);
    lcdMostrar("Servos", p.nome);
    servos(p.dir, p.esq);
    delay(TEMPO_SERVO);
    servos(0, 0);
    delay(500);
  }

  Serial.println("  final: os dois frente por 2 segundos");
  lcdMostrar("Servos", "giro final 2s");
  servos(-VEL_TESTE, VEL_TESTE);
  delay(2000);
  servos(0, 0);

  Serial.println("  parado (90) - as rodas devem ficar totalmente paradas");
  lcdMostrar("Servos", "parado");
  servos(0, 0);
  delay(1500);
  Serial.println("OK: se alguma roda gira devagar quando deveria estar parada, ajuste o trimpot do servo.");
  desligarServos();
  Serial.println("Servos desligados (sem pulso). Agora as rodas devem parar de vez.");
}

// liga o MPU6050 (so na primeira vez que achar)
void iniciarMpu() {
  if (mpuOk) return;
  mpuOk = mpu.begin(0x68, &Wire1) || mpu.begin(0x69, &Wire1);
  if (mpuOk) {
    mpu.setAccelerometerRange(MPU6050_RANGE_2_G);
    mpu.setGyroRange(MPU6050_RANGE_250_DEG);
    mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  }
}

void testeMpu() {
  titulo("MPU6050 (acelerometro e giroscopio)");
  iniciarMpu();
  if (!mpuOk) {
    Serial.println("FALHOU: MPU6050 nao encontrado em SDA 22 / SCL 23.");
    lcdMostrar("MPU6050", "nao encontrado");
    return;
  }

  Serial.println("Fazendo 5 leituras. Incline o robo para ver os valores mudarem.");
  for (int i = 0; i < 5; i++) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    Serial.printf("  acel (m/s2) x:%6.2f y:%6.2f z:%6.2f | giro (rad/s) x:%5.2f y:%5.2f z:%5.2f | temp: %.1f C\n",
                  a.acceleration.x, a.acceleration.y, a.acceleration.z,
                  g.gyro.x, g.gyro.y, g.gyro.z, temp.temperature);
    lcdMostrar("X" + String(a.acceleration.x, 1) + " Y" + String(a.acceleration.y, 1),
               "Z" + String(a.acceleration.z, 1) + " T" + String(temp.temperature, 0) + "C");
    delay(500);
  }
  Serial.println("OK: parado e deitado, o eixo Z deve marcar perto de 9.8 m/s2.");
}

// o BMP280 ja esta nas bibliotecas do projeto; se estiver no mesmo barramento do MPU, e testado tambem
void testeBmp() {
  titulo("BMP280 (pressao e temperatura) - opcional");
  if (!bmpOk) bmpOk = bmp.begin(0x76) || bmp.begin(0x77);
  if (!bmpOk) {
    Serial.println("Nao encontrado em SDA 22 / SCL 23 (ignore se o robo nao usa BMP280).");
    return;
  }
  for (int i = 0; i < 3; i++) {
    float t = bmp.readTemperature();
    float p = bmp.readPressure() / 100.0f;
    Serial.printf("  temp: %.1f C   pressao: %.1f hPa\n", t, p);
    lcdMostrar("BMP280 " + String(t, 1) + "C", String(p, 1) + " hPa");
    delay(500);
  }
  Serial.println("OK");
}

// mostra o MPU6050 sem parar ate apertar qualquer tecla
void monitorSensores() {
  titulo("Monitor continuo do MPU6050 (aperte qualquer tecla para sair)");
  iniciarMpu();
  if (!mpuOk) {
    Serial.println("FALHOU: MPU6050 nao encontrado em SDA 22 / SCL 23.");
    return;
  }
  while (Serial.available()) Serial.read();
  while (!Serial.available()) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    Serial.printf("acel x:%.2f y:%.2f z:%.2f | giro x:%.2f y:%.2f z:%.2f\n",
                  a.acceleration.x, a.acceleration.y, a.acceleration.z,
                  g.gyro.x, g.gyro.y, g.gyro.z);
    lcdMostrar("X" + String(a.acceleration.x, 1) + " Y" + String(a.acceleration.y, 1),
               "Z" + String(a.acceleration.z, 1));
    delay(250);
  }
  while (Serial.available()) Serial.read();
}

void menu() {
  Serial.println();
  Serial.println("---------------- MENU ----------------");
  Serial.println(" 1 = LED RGB");
  Serial.println(" 2 = servos (rodas vao girar!)");
  Serial.println(" 3 = tela LCD");
  Serial.println(" 4 = MPU6050");
  Serial.println(" 5 = BMP280");
  Serial.println(" 6 = escanear I2C do LCD (SDA 19 / SCL 18)");
  Serial.println(" 7 = escanear I2C do MPU (SDA 22 / SCL 23)");
  Serial.println(" 8 = monitor continuo do MPU6050");
  Serial.println("--------------------------------------");
  Serial.println("O que voce quer testar? Digite o numero e aperte Enter:");
}

// ================= setup / loop =================

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("##### TESTE DE COMPONENTES DO ROBO #####");

  // dois barramentos I2C separados
  Wire.begin(lcdsda, lcdscl);
  Wire1.begin(mpusda, mpuscl);
  Wire.setTimeOut(20);
  Wire1.setTimeOut(20);

  pinMode(red, OUTPUT);
  pinMode(green, OUTPUT);
  pinMode(blue, OUTPUT);
  ledCor(0, 0, 0);

  desligarServos(); //so recebem pulso durante o teste dos servos

  // ja tenta escrever na tela LCD I2C logo ao ligar
  iniciarLcd();
  if (lcdOk) {
    lcdMostrar("Teste do robo", "Aguardando...");
  } else {
    Serial.println("LCD nao encontrado ao ligar (veja o teste 6 ou 3 para diagnosticar).");
  }

  menu();
}

void loop() {
  if (!Serial.available()) return;
  char c = Serial.read();
  switch (c) {
    case '1': testeLed(); break;
    case '2': testeServos(); break;
    case '3': testeLcd(); break;
    case '4': testeMpu(); break;
    case '5': testeBmp(); break;
    case '6': testeI2CLcd(); break;
    case '7': testeI2CMpu(); break;
    case '8': monitorSensores(); break;
    case '\r': case '\n': case ' ': return; //ignora Enter e espacos
    default:
      Serial.printf("Opcao '%c' invalida.\n", c);
      break;
  }
  menu();
}
