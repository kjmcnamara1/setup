-- Ported from ~/.config/nvim (Phase 0)

-- Custom tree-sitter predicate for mise.toml bash/script injections.
neo.api.add_predicate("is-mise?", function(ctx)
  return ctx.path ~= nil and ctx.path:match(".*mise.*%.toml$") ~= nil
end)

-- mini.ai custom textobjects
local to = require("neo.textobjects")
local extra = require("neo.textobjects.extra")
to.config.n_lines = 500
to.add {
  o = {
    query = {
      a = { "@block.outer", "@conditional.outer", "@loop.outer" },
      i = { "@block.inner", "@conditional.inner", "@loop.inner" },
    },
  },
  A = { query = { a = "@assignment.outer", i = "@assignment.inner" } },
  m = { query = { a = "@function.outer", i = "@function.inner" } },
  c = { query = { a = "@comment.outer", i = "@comment.inner" } },
  C = { query = { a = "@class.outer", i = "@class.inner" } },
  Q = { pattern = [[(["'])%1%1.-%1%1%1]], inner = "^...().-()...$" },
  e = {
    pattern = {
      "%u[%l%d]+%f[^%l%d]",
      "%f[%S][%l%d]+%f[^%l%d]",
      "%f[%P][%l%d]+%f[^%l%d]",
      "^[%l%d]+%f[^%l%d]",
    },
  },
  i = extra.indent,
  l = extra.line,
  N = extra.number,
  B = extra.buffer,
  f = extra.call,
  F = { pattern = "%f[%w_%.][%w_%.]+%b()", inner = "^.-%(().*()%)$" },
}

-- Neovim-style key bindings (applied after runtime/plugin/*.lua)
local picker = require("neo.picker")
neo.keys.normal["g r n"] = "rename_symbol"
neo.keys.normal["g r r"] = function() picker.pick("lsp_references") end
neo.keys.normal["g r d"] = "goto_declaration"
neo.keys.normal["g r i"] = "goto_implementation"
neo.keys.normal["g r t"] = "goto_type_definition"
neo.keys.normal["g o"] = function() picker.pick("lsp_symbols") end
neo.keys.normal["g O"] = function() picker.pick("lsp_workspace_symbols") end
neo.keys.normal["space ,"] = function() picker.pick("buffers") end
neo.keys.normal["space s d"] = function() picker.pick("diagnostics_workspace") end
neo.keys.normal["space s D"] = function() picker.pick("diagnostics") end
neo.keys.normal["space s P"] = function() picker.pick("pickers") end
neo.keys.normal["space s k"] = function() picker.pick("keymaps") end
neo.keys.normal["ctrl-s"] = function() require("neo.save").save_or_prompt() end

-- Comment.nvim's keys (replace Helix's `g c`/`g b` window motions)
local comment = require("neo.comment")
neo.keys.normal["g c"] = function() comment.toggle_lines() end
neo.keys.normal["g b"] = function() comment.toggle_block() end
neo.keys.normal["g #"] = function() comment.toggle_lines({ double = true }) end

-- flash.nvim's `S` (Treesitter) and `R` (Treesitter search), replacing
-- Helix's `S` (split selection) and `R` (replace with yanked) here.
local flash = require("neo.flash")
neo.keys.normal["S"] = function() flash.treesitter() end
neo.keys.extend["R"] = function() flash.treesitter_search() end
