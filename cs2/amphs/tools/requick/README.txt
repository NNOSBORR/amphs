RE rapido sem IDA (pefile + capstone). Rodar com `python -I` de dentro de
game/csgo/bin/win64 (ou passar o caminho da DLL). Enderecos sao RVAs em hexa.

  str_xref.py   <dll> <string> [...]      onde o codigo referencia cada string (lea rip-rel)
  global_xref.py <dll> <lo> <hi>          quem le/escreve globais nessa faixa de RVA
  fn_bounds.py  <dll> <rva> [...]         inicio/fim da funcao pelo .pdata
  callers.py    <dll> <rva> [...]         call/jmp diretos + ponteiros absolutos pra funcao
  pedis.py      <dll> <rva>:<tamanho> ... disassembly com strings e floats anotados

Nao chamar um script de dis.py: colide com o modulo `dis` do Python (capstone importa inspect).
Usado em 2026-11-13 pra achar o frost nativo do CS2 (features/world/frost.hpp).
