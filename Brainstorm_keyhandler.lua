local lovely = require("lovely")
local nativefs = require("nativefs")

Brainstorm.AUTOREROLL = {}

local saveKeys = { "1", "2", "3", "4", "5" }

-- Track ctrl state ourselves to handle OS-level remappings (e.g. caps lock -> ctrl on macOS)
-- that may not be reflected by love.keyboard.isDown
Brainstorm.ctrlDown = false

local function isCtrl(key)
	return key == "lctrl" or key == "rctrl"
end

function Brainstorm.key_press_update(key)
	if isCtrl(key) then Brainstorm.ctrlDown = true end

	-- Brainstorm Key Handler
	for i, k in ipairs(saveKeys) do
		--  SaveState
		if key == k and love.keyboard.isDown(Brainstorm.SETTINGS.keybinds.saveState) then
			if G.STAGE == G.STAGES.RUN then
				compress_and_save(G.SETTINGS.profile .. "/" .. "saveState" .. k .. ".jkr", G.ARGS.save_run)
				saveManagerAlert("Saved state to slot [" .. k .. "]")
			end
		end
		--  LoadState
		if key == k and love.keyboard.isDown(Brainstorm.SETTINGS.keybinds.loadState) then
			G:delete_run()
			G.SAVED_GAME = get_compressed(G.SETTINGS.profile .. "/" .. "saveState" .. k .. ".jkr")
			if G.SAVED_GAME ~= nil then
				G.SAVED_GAME = STR_UNPACK(G.SAVED_GAME)
			end
			G:start_run({
				savetext = G.SAVED_GAME,
			})
			saveManagerAlert("Loaded save from slot [" .. k .. "]")
		end
  end
	--  FastReroll
	if key == Brainstorm.SETTINGS.keybinds.rerollSeed and Brainstorm.ctrlDown then
		FastReroll()
	end
	if key == Brainstorm.SETTINGS.keybinds.autoReroll and Brainstorm.ctrlDown then
		Brainstorm.AUTOREROLL.autoRerollActive = not Brainstorm.AUTOREROLL.autoRerollActive
	end
end

function Brainstorm.key_release_update(key)
	if isCtrl(key) then Brainstorm.ctrlDown = false end
end
