# 💊 Amphestamine — bot do Discord do amphs.club

Organiza o servidor inteiro com um comando (`/setup`) e depois cuida de verificação, tickets, logs, automod e moderação.

## 1. Criar o bot (5 min, feito por você)

1. https://discord.com/developers/applications → **New Application** → nome `Amphestamine`.
2. Aba **Bot**:
   - coloque o avatar (a caveira do site serve) e clique **Reset Token** → copie o token.
   - ligue **Server Members Intent** e **Message Content Intent** → Save.
3. Copie `.env.example` para `.env` e cole o token em `DISCORD_TOKEN=`.
   Opcional: `GUILD_ID=` com o ID do servidor do amphs.
4. Aba **OAuth2 → URL Generator**: marque `bot` + `applications.commands`, permissão **Administrator**, abra o link e adicione ao servidor.
   (O bot também imprime esse link no console se ainda não estiver no servidor.)
5. **Server Settings → Roles**: arraste o cargo **Amphestamine** para o TOPO (acima de todos os cargos que ele vai gerenciar).

> Nunca mande o token pra ninguém nem cole em chat. Se vazar: Reset Token.

## 2. Rodar

```
start.bat
```
(ou `npm start`). Reinicia sozinho se cair. Precisa ficar ligado 24/7 — PC ligado ou uma VPS (a hospedagem da Hostinger do site é só PHP, não roda bot).

## 3. Organizar o servidor

No Discord, como admin: **`/setup`**

- Faz **backup JSON** do servidor antes (vem anexado na resposta + fica em `backups/`).
- Cria/ajusta os cargos: Owner, Admin, Moderator, Support, Media, Premium, Member.
- Cria as categorias e canais do layout, com permissões:
  - 📌 START HERE (welcome, rules, verify) — visível pra todo mundo
  - 📢 INFORMATION (announcements, changelog, status, giveaways) — só leitura
  - 💬 COMMUNITY · 💎 PREMIUM · 🎫 SUPPORT · 🔊 VOICE · 🛡️ STAFF · 📂 TICKETS
- **Reaproveita** o que já existe: `#geral` vira `💬・general`, `#anuncios` vira `📢・announcements`, cargo `membro` vira `Member`, `vip` vira `Premium` etc. Nada é duplicado.
- Quem já estava no servidor ganha **Member** automaticamente (ninguém perde acesso).
- Posta os painéis: regras, verificação, tickets, FAQ, boas-vindas.
- **Não apaga nada.** Canais que não estão no layout são só listados; `/setup archive:true` move eles para 🗄️ ARCHIVE (só staff vê).

Pode rodar `/setup` de novo sempre que mudar o `src/config.js` — é idempotente.

## Comandos

| Quem | Comando | O quê |
|---|---|---|
| todos | `/status` | site amphs.club online? |
| todos | `/close` | fecha seu ticket |
| admin | `/setup` `/backup` | organizar / snapshot |
| staff | `/panel` | republica regras/verify/tickets/faq/welcome |
| staff | `/announce` | embed em announcements/changelog/status/giveaways/loader |
| staff | `/cheatstatus` | 🟢 undetected / 🟡 updating / 🔴 down no canal status |
| staff | `/premium @user` | dá/tira Premium |
| mod | `/purge` `/timeout` `/kick` `/ban` `/unban` `/lock` `/unlock` `/slowmode` | moderação (tudo vai pro 🔨・mod-log) |
| staff | `/add @user` | adiciona alguém num ticket |

## Automático

- **Verificação**: botão em ✅・verify dá o cargo Member; o canal some depois.
- **Tickets**: 4 tipos (compra, HWID reset, bug, outro) → modal → canal privado; Claim/Close; transcript .txt em 🗂️・transcripts + DM pro dono.
- **Logs** (📝・logs): entrou (com idade da conta), saiu, cargos, apelido, mensagem apagada/editada.
- **Automod** (staff é imune): apaga convite de outro Discord, timeout por mass-mention (6+) e flood (6 msgs em 5 s).

## Personalizar

Tudo em `src/config.js`: nomes/emoji/ordem dos canais, cargos e cores, regras, FAQ, links. Depois `/setup`.

Teste offline sem token: `npm run check` (simula um servidor bagunçado e roda o setup).
