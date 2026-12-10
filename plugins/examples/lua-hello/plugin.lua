-- Ejemplo de plugin Lua para Folio.
-- El anfitrión dibuja la tabla devuelta por render() con Cairo.

plugin = {
  id = "org.folio.lua-greeting",
  name = "Saludo Lua",
  version = "1.0.0",
}

function render(block)
  local count = block.state.count or 0
  local progress = math.min(count / 10, 1)
  -- block.theme ({r,g,b} components) is present when the host shares one;
  -- fall back to the historical fixed light colors otherwise.
  local theme = block.theme
  local bg = theme and theme.paper or "#fbfbfb"
  local border = theme and theme.border or "#deddda"
  local fg = theme and theme.text or "#111111"
  local sub = theme and theme.text_secondary or "#555555"
  local accent = theme and theme.accent or "#3584e4"
  return {
    { kind = "rect", x = 0, y = 0, w = block.width, h = block.height,
      color = bg, stroke = border, radius = 8 },
    { kind = "text", x = 14, y = 12, size = 16, weight = "bold",
      color = fg, text = "Hola desde Lua" },
    { kind = "text", x = 14, y = 36, size = 12, color = sub,
      text = "Activado " .. count .. " veces" },
    { kind = "progress", x = 14, y = 62, w = block.width - 28, h = 10,
      value = progress, color = accent },
    { kind = "text", x = 14, y = block.height - 10, size = 10,
      color = sub, text = "Doble clic para activar" },
  }
end

function handle_event(block, event)
  if event.type == "activate" then
    block.state.count = (block.state.count or 0) + 1
    return block.state
  end
end
