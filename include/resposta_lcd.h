// Leitura da resposta da camera (camera-eba) e paginacao para a tela LCD.
//
// Protocolo (igual ao camera.py do repositorio camera-eba):
//   GET http://<PC da camera>:7050/resposta/ultima
//   200 -> {"numero": 3, "pergunta": "...", "resposta": "...", "data_hora": "2026-11-30T23:18:24-03:00"}
//   404 -> ainda nao ha respostas
//   O JSON vem em UTF-8 com acentos (ensure_ascii=False) e pode ser bem longo.
//
// Para nao estourar a memoria do ESP32, o JSON nao e carregado inteiro: ele e lido
// caractere por caractere direto da conexao. So "numero", "data_hora" e "resposta"
// sao guardados; a "pergunta" e qualquer outro campo sao descartados enquanto chegam.
// A resposta e convertida na hora para o que o LCD (HD44780) consegue mostrar
// (sem acentos, sem Markdown, espacos juntados) e cortada em RESPOSTA_MAX_CHARS.
//
// Este arquivo nao depende do Arduino, para poder ser testado no PC com g++.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef RESPOSTA_MAX_CHARS
#define RESPOSTA_MAX_CHARS 1200 // ~75 linhas de 16 colunas; o resto vira "..."
#endif

#define LCD_GRAU 0xDF // simbolo de grau na tabela de caracteres do HD44780

struct Resposta {
  long numero = 0;        // numero da resposta na camera (1, 2, 3...)
  char dataHora[40] = ""; // junto com o numero identifica a resposta (a camera recomeca do 1 ao reiniciar)
  char texto[RESPOSTA_MAX_CHARS + 1] = "";
  size_t tamanho = 0;
  bool cortada = false;   // a resposta era maior que RESPOSTA_MAX_CHARS
  bool temTexto = false;  // o campo "resposta" apareceu no JSON

  void limpar() {
    numero = 0;
    dataHora[0] = '\0';
    texto[0] = '\0';
    tamanho = 0;
    cortada = false;
    temTexto = false;
  }

  bool mesmaQue(const Resposta &outra) const {
    return numero == outra.numero && strcmp(dataHora, outra.dataHora) == 0;
  }
};

// Le o JSON de /resposta/ultima um caractere por vez e preenche uma Resposta.
class LeitorResposta {
 public:
  explicit LeitorResposta(Resposta &destino) : r(destino) { reiniciar(); }

  void reiniciar() {
    r.limpar();
    profundidade = 0;
    estado = FORA;
    esperandoValor = false;
    lendoChave = false;
    chave[0] = '\0';
    tamChave = 0;
    destino = IGNORAR;
    utf8Faltam = 0;
    codigo = 0;
    hexLidos = 0;
    ultimoEspaco = true;
    lendoNumero = false;
  }

  void ler(char ch) {
    uint8_t c = (uint8_t)ch;
    switch (estado) {
      case FORA:
        lerFora(c);
        break;
      case TEXTO:
        if (c == '"') {
          fimTexto();
        } else if (c == '\\') {
          estado = ESCAPE;
        } else {
          byteUtf8(c);
        }
        break;
      case ESCAPE:
        estado = TEXTO;
        switch (c) {
          case 'n': case 'r': case 't': case 'b': case 'f': caractere(' '); break;
          case 'u': estado = UNICODE; codigo = 0; hexLidos = 0; break;
          default: caractere(c); break; // \" \\ \/
        }
        break;
      case UNICODE: {
        int v = valorHex(c);
        codigo = (codigo << 4) | (v < 0 ? 0 : v);
        if (++hexLidos == 4) {
          estado = TEXTO;
          // metades de pares substitutos (emojis) sao descartadas
          if (codigo < 0xD800 || codigo > 0xDFFF) caractere(codigo);
        }
        break;
      }
    }
  }

  // a resposta tem o minimo para ser mostrada
  bool completa() const { return r.numero > 0 && r.temTexto; }

 private:
  enum Estado { FORA, TEXTO, ESCAPE, UNICODE };
  enum Destino { IGNORAR, CHAVE, DATA_HORA, TEXTO_RESPOSTA };

  Resposta &r;
  int profundidade;
  Estado estado;
  bool esperandoValor;
  bool lendoChave;
  char chave[12];
  size_t tamChave;
  Destino destino;
  uint8_t utf8Faltam;
  uint32_t codigo;
  uint8_t hexLidos;
  bool ultimoEspaco;
  bool lendoNumero;

  static int valorHex(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  void lerFora(uint8_t c) {
    if (lendoNumero && !(c >= '0' && c <= '9')) lendoNumero = false;
    switch (c) {
      case '{': case '[':
        profundidade++;
        esperandoValor = false;
        break;
      case '}': case ']':
        profundidade--;
        esperandoValor = false;
        break;
      case ':':
        if (profundidade == 1) esperandoValor = true;
        break;
      case ',':
        if (profundidade == 1) esperandoValor = false;
        break;
      case '"':
        iniciarTexto();
        break;
      default:
        // valor numerico de "numero" (so no objeto principal)
        if (profundidade == 1 && esperandoValor && strcmp(chave, "numero") == 0 && c >= '0' && c <= '9') {
          if (!lendoNumero) { r.numero = 0; lendoNumero = true; }
          if (r.numero < 100000000L) r.numero = r.numero * 10 + (c - '0');
        }
        break;
    }
  }

  void iniciarTexto() {
    estado = TEXTO;
    utf8Faltam = 0;
    if (profundidade != 1) {
      destino = IGNORAR;
    } else if (!esperandoValor) {
      destino = CHAVE;
      tamChave = 0;
      chave[0] = '\0';
    } else if (strcmp(chave, "resposta") == 0) {
      destino = TEXTO_RESPOSTA;
      r.temTexto = true;
      r.tamanho = 0;
      r.texto[0] = '\0';
      r.cortada = false;
      ultimoEspaco = true; // nao comeca com espaco
    } else if (strcmp(chave, "data_hora") == 0) {
      destino = DATA_HORA;
      r.dataHora[0] = '\0';
    } else {
      destino = IGNORAR; // "pergunta" e outros campos: descartados
    }
  }

  void fimTexto() {
    estado = FORA;
    if (destino == TEXTO_RESPOSTA) {
      while (r.tamanho > 0 && r.texto[r.tamanho - 1] == ' ') r.texto[--r.tamanho] = '\0';
    }
    if (destino != CHAVE) esperandoValor = false;
    destino = IGNORAR;
  }

  // junta os bytes UTF-8 em um codigo Unicode
  void byteUtf8(uint8_t c) {
    if (c < 0x80) { utf8Faltam = 0; caractere(c); return; }
    if ((c & 0xC0) == 0x80) {
      if (utf8Faltam == 0) return; // byte solto: ignora
      codigo = (codigo << 6) | (c & 0x3F);
      if (--utf8Faltam == 0) caractere(codigo);
      return;
    }
    if ((c & 0xE0) == 0xC0) { codigo = c & 0x1F; utf8Faltam = 1; }
    else if ((c & 0xF0) == 0xE0) { codigo = c & 0x0F; utf8Faltam = 2; }
    else if ((c & 0xF8) == 0xF0) { codigo = c & 0x07; utf8Faltam = 3; }
    else utf8Faltam = 0;
  }

  void caractere(uint32_t cp) {
    if (destino == CHAVE) {
      if (tamChave + 1 < sizeof(chave) && cp < 0x80) { chave[tamChave++] = (char)cp; chave[tamChave] = '\0'; }
      else chave[0] = '\0', tamChave = sizeof(chave); // chave grande demais: nao e nenhuma das nossas
      return;
    }
    if (destino == DATA_HORA) {
      size_t n = strlen(r.dataHora);
      if (n + 1 < sizeof(r.dataHora) && cp < 0x80) { r.dataHora[n] = (char)cp; r.dataHora[n + 1] = '\0'; }
      return;
    }
    if (destino == TEXTO_RESPOSTA) paraLcd(cp);
  }

  // converte um caractere Unicode para o que o LCD mostra
  void paraLcd(uint32_t cp) {
    if (cp < 0x80) {
      char c = (char)cp;
      if (c == '*' || c == '#' || c == '`') return;    // Markdown (negrito, titulos, codigo)
      if (c == '\\') c = '/';                          // o LCD mostra iene no lugar da barra invertida
      if (c == '~') c = '-';                           // e uma seta no lugar do til
      if (c < 0x20 || c == 0x7F) c = ' ';
      escrever(c);
      return;
    }
    if (cp >= 0xC0 && cp <= 0xFF) {
      // tabela Latin-1 sem acento, de 0xC0 a 0xFF
      static const char semAcento[] =
          "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs"
          "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
      escrever(semAcento[cp - 0xC0]);
      return;
    }
    switch (cp) {
      case 0xA0: escrever(' '); return;
      case 0xB0: escrever((char)LCD_GRAU); return; // grau
      case 0xBA: escrever('o'); return;            // numero ordinal 1o
      case 0xAA: escrever('a'); return;
      case 0xB2: escrever("^2"); return;
      case 0xB3: escrever("^3"); return;
      case 0xB5: escrever('u'); return;            // micro
      case 0xB7: case 0x2022: case 0x2013: case 0x2014: escrever('-'); return;
      case 0x2018: case 0x2019: case 0xB4: escrever('\''); return;
      case 0x201C: case 0x201D: case 0xAB: case 0xBB: escrever('"'); return;
      case 0x2026: escrever("..."); return;
      case 0x2192: escrever("->"); return;
      case 0x2248: escrever("~="); return;
      case 0x2260: escrever("!="); return;
      case 0x2264: escrever("<="); return;
      case 0x2265: escrever(">="); return;
      case 0x221A: escrever("raiz "); return;
      case 0x3C0: case 0x3A0: escrever("pi"); return;
      case 0x3B1: escrever("alfa"); return;
      case 0x3B2: escrever("beta"); return;
      case 0x3B8: escrever("teta"); return;
      case 0x3C4: escrever("tau"); return;
      case 0x3B4: case 0x394: escrever("delta"); return;
      case 0x3C9: case 0x3A9: escrever("omega"); return;
      default: return; // emojis e outros simbolos: o LCD nao tem, descarta
    }
  }

  void escrever(const char *s) {
    while (*s) escrever(*s++);
  }

  void escrever(char c) {
    if (r.cortada) return;
    if (c == ' ') {
      if (ultimoEspaco) return; // junta espacos e quebras de linha
      ultimoEspaco = true;
    } else {
      ultimoEspaco = false;
    }
    if (r.tamanho + 3 >= RESPOSTA_MAX_CHARS) {
      // sem espaco: termina com "..." e ignora o resto do texto
      while (r.tamanho > 0 && r.texto[r.tamanho - 1] == ' ') r.tamanho--;
      for (int i = 0; i < 3; i++) r.texto[r.tamanho++] = '.';
      r.texto[r.tamanho] = '\0';
      r.cortada = true;
      return;
    }
    r.texto[r.tamanho++] = c;
    r.texto[r.tamanho] = '\0';
  }
};

// Quebra de linha por palavra: devolve quantos caracteres cabem na linha que comeca
// em "inicio" (ja pulando espacos) e onde comeca a linha seguinte.
// Palavras maiores que a largura sao cortadas.
inline size_t proximaLinha(const char *texto, size_t tamanho, size_t &inicio, size_t colunas, size_t &seguinte) {
  while (inicio < tamanho && texto[inicio] == ' ') inicio++;
  if (inicio >= tamanho) { seguinte = tamanho; return 0; }
  if (tamanho - inicio <= colunas) { seguinte = tamanho; return tamanho - inicio; }
  // procura o ultimo espaco que deixa a palavra inteira na linha
  for (size_t p = inicio + colunas; p > inicio; p--) {
    if (texto[p] == ' ') { seguinte = p + 1; return p - inicio; }
  }
  seguinte = inicio + colunas;
  return colunas;
}
