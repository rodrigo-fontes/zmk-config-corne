# zmk-config-corne

Firmware ZMK do Corne (nice!nano v2, OLED SSD1306 128x32, RGB WS2812) do Rodrigo Fontes,
com o layout estilo Glove80 (camadas **BAS**, **LOW**, **RAI**, **MAG**) e ZMK Studio habilitado.

## Hardware

| Item | Valor |
| --- | --- |
| Controladora | nice!nano v2 (`nice_nano`, revisão padrão 2.0.0 no ZMK atual) |
| Shield | `corne_left` / `corne_right` (6 colunas, 42 teclas, layout físico `foostan_corne_6col_layout`) |
| Display | SSD1306 128x32 I2C |
| RGB | WS2812 underglow |
| Nome Bluetooth/USB | `Corne_Oled_RGB` |

## Arquivos gerados pelo GitHub Actions

- `corne_left-nice_nano-zmk.uf2` — metade esquerda (central), com ZMK Studio via USB
- `corne_right-nice_nano-zmk.uf2` — metade direita (periférica)
- `settings_reset-nice_nano-zmk.uf2` — limpa as configurações salvas (Bluetooth/pareamento das metades)

## Telas OLED (`src/custom_status_screen.c`)

- **Esquerda (central):** bateria em %, USB ou perfil Bluetooth + conexão, camada ativa
  (`BAS`/`LOW`/`RAI`/`MAG`) e WPM; após 5 s sem teclas, o pet do FlipKin animado (tentáculos, piscada, flutuação e bolhas).
- **Direita (periférica):** conexão com a esquerda e bateria em %; após 5 s sem teclas nela, a logo do FlipKin animada (o livro sendo lido e as barras em onda).
  Com o Caps Lock ligado aparece o selo `CAPS`; ligar ou desligar o Caps mostra essa tela por 5 s. O computador avisa a
  esquerda, que repassa para a direita (`src/caps_resync.c` reenvia quando a direita reconecta), então as duas metades
  precisam do firmware novo. No Bluetooth do Mac talvez seja preciso esquecer o teclado e parear de novo.
- Após 30 s sem teclas a tela e os LEDs apagam; qualquer tecla acende de novo.

O pino VCC (`EXT_POWER`) alimenta os LEDs **e** o OLED. Por isso
`CONFIG_ZMK_RGB_UNDERGLOW_EXT_POWER` precisa ficar em `n` (ver `src/oled_power.c`).

A bateria da direita também é reportada ao computador como um segundo serviço de bateria (proxy).

## Como gravar

1. Antes de gravar, se ainda não tiver, faça backup do firmware original de cada metade:
   dê dois cliques no reset e copie o `CURRENT.UF2` do drive que aparece.
2. Se as metades não se conectarem depois da gravação, grave `settings_reset` em cada metade,
   depois grave o firmware novo em cada uma (esquerda e direita).
3. Para gravar: dois cliques rápidos no reset da metade, copie o `.uf2` correspondente para o drive.

## ZMK Studio

Conecte a metade esquerda por USB e abra https://zmk.studio. O desbloqueio (`&studio_unlock`)
está na camada MAG, polegar esquerdo do meio.
