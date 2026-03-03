local lovely = require("lovely")
local nativefs = require("nativefs")

Brainstorm.AUTOREROLL = {}

-- ---------------------------------------------------------------------------
-- Native C library (optional, macOS dylib for fast seed searching)
-- Falls back to pure-Lua implementation if unavailable.
-- ---------------------------------------------------------------------------
Brainstorm.native = nil
Brainstorm.ffi = nil
do
    local ok, ffi = pcall(require, "ffi")
    if ok and ffi then
        ffi.cdef[[
            const char *brainstorm_search(
                const char *start_seed,
                int         max_seeds,
                const char *tag,
                const char *pack_list,
                int         souls,
                const char *voucher,
                const char *legendary,
                bool        inst_observatory,
                const char *spectral_card
            );
        ]]
        local dylib_path = lovely.mod_dir .. "/Brainstorm/brainstorm.dylib"
        if nativefs.getInfo(dylib_path) then
            local lib_ok, lib = pcall(ffi.load, dylib_path)
            if lib_ok and lib then
                Brainstorm.native = lib
                Brainstorm.ffi = ffi
            end
        end
    end
end

G.FUNCS.change_search_tag = function(x)
	Brainstorm.SETTINGS.autoreroll.searchTagID = x.to_key
	Brainstorm.SETTINGS.autoreroll.searchTag = Brainstorm.SearchTagList[x.to_val]
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end

G.FUNCS.change_search_pack = function(x)
	Brainstorm.SETTINGS.autoreroll.searchPackID = x.to_key
	Brainstorm.SETTINGS.autoreroll.searchPack = Brainstorm.SearchPackList[x.to_val]
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end

G.FUNCS.change_search_soul_count = function(x)
	Brainstorm.SETTINGS.autoreroll.searchForSoul = x.to_val
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end

G.FUNCS.change_seeds_per_frame = function(x)
	Brainstorm.SETTINGS.autoreroll.seedsPerFrameID = x.to_key
	Brainstorm.SETTINGS.autoreroll.seedsPerFrame = Brainstorm.seedsPerFrame[x.to_val]
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end

G.FUNCS.change_search_voucher = function(x)
	Brainstorm.SETTINGS.autoreroll.searchVoucherID = x.to_key
	Brainstorm.SETTINGS.autoreroll.searchVoucher = Brainstorm.SearchVoucherList[x.to_val]
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end

G.FUNCS.change_search_legendary = function(x)
	Brainstorm.SETTINGS.autoreroll.searchLegendaryID = x.to_key
	Brainstorm.SETTINGS.autoreroll.searchLegendary = Brainstorm.SearchLegendaryList[x.to_val]
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end

G.FUNCS.change_search_spectral_card = function(x)
	Brainstorm.SETTINGS.autoreroll.searchSpectralCardID = x.to_key
	Brainstorm.SETTINGS.autoreroll.searchSpectralCard = Brainstorm.SearchSpectralCardList[x.to_val]
	nativefs.write(lovely.mod_dir .. "/Brainstorm/settings.lua", STR_PACK(Brainstorm.SETTINGS))
end


Brainstorm.AUTOREROLL.autoRerollActive = false
Brainstorm.AUTOREROLL.rerollInterval = 0.01 -- Time interval between rerolls (in seconds)
Brainstorm.AUTOREROLL.rerollTimer = 0

function FastReroll()
	G.GAME.viewed_back = nil
	G.run_setup_seed = G.GAME.seeded
	G.challenge_tab = G.GAME and G.GAME.challenge and G.GAME.challenge_tab or nil
	G.forced_seed, G.setup_seed = nil, nil
	if G.GAME.seeded then
		G.forced_seed = G.GAME.pseudorandom.seed
	end
	local current_stake = G.GAME.stake
	local _seed = G.run_setup_seed and G.setup_seed or G.forced_seed or nil
	local _challenge = G.challenge_tab
	if not G.challenge_tab then
		_stake = current_stake or G.PROFILES[G.SETTINGS.profile].MEMORY.stake or 1
	else
		_stake = 1
	end
	G:delete_run()
	G:start_run({ stake = _stake, seed = _seed, challenge = _challenge })
end

-- Build the voucher pool for prediction, given a set of already-used voucher keys.
-- Mirrors get_current_pool('Voucher') logic: vouchers with unmet requires are excluded.
function Brainstorm.build_voucher_pool(used_vouchers)
	used_vouchers = used_vouchers or {}
	local pool = {}
	for k, v in ipairs(G.P_CENTER_POOLS['Voucher']) do
		local add = false
		if v.set == 'Voucher' and not used_vouchers[v.key] then
			local include = true
			if v.requires then
				for _, req in pairs(v.requires) do
					if not used_vouchers[req] then
						include = false
					end
				end
			end
			if include then add = true end
		end
		if add then
			pool[#pool + 1] = v.key
		else
			pool[#pool + 1] = 'UNAVAILABLE'
		end
	end
	return pool
end

-- Predict which voucher key appears for a given seed and ante (1-indexed).
-- Simulates the pseudorandom state evolution across antes by advancing the
-- stateful pseudoseed 'Voucher' key (ante-1) times before sampling.
-- used_vouchers: table of voucher keys already purchased (affects pool eligibility).
function Brainstorm.predict_voucher(seed, ante, used_vouchers)
	ante = ante or 1
	used_vouchers = used_vouchers or {}
	-- Simulate pseudorandom state for 'Voucher' up to the target ante.
	-- Initialize state from seed, then advance (ante - 1) times to reach the right state.
	local state = pseudohash('Voucher' .. seed)
	for i = 1, ante - 1 do
		state = math.abs(tonumber(string.format("%.13f", (2.134453429141 + state * 1.72431234) % 1)))
	end
	local hashed = pseudohash(seed)
	local pseed = (state + hashed) / 2

	local pool = Brainstorm.build_voucher_pool(used_vouchers)
	local _, key = pseudorandom_element(pool, pseed)
	local resample = 1
	while pool[key] == 'UNAVAILABLE' do
		-- Immolate resample key: "Voucher" + ante + "_resample" + (resample+1) + seed
		_, key = pseudorandom_element(pool, Brainstorm.pseudoseed('Voucher' .. ante .. '_resample' .. (resample + 1), seed))
		resample = resample + 1
	end
	return pool[key]
end

-- Build the ante-1 legendary joker pool for prediction.
-- All 5 legendaries are always available at run start (rarity=4 bypasses unlock check).
function Brainstorm.build_legendary_pool()
	local pool = {}
	for k, v in ipairs(G.P_JOKER_RARITY_POOLS[4]) do
		pool[#pool + 1] = v.key
	end
	return pool
end

-- Predict which legendary joker appears for a given seed.
-- Key is 'Joker4' + seed (no source or ante component, per Balatro >= 1.0.1).
-- All 5 legendaries are always available so no resample needed.
function Brainstorm.predict_legendary(seed)
	local pool = Brainstorm.build_legendary_pool()
	-- Use predict_seed path: pseudohash('Joker4' .. seed) -> advance -> combine with hashed_seed
	local pseed = Brainstorm.pseudoseed('Joker4', seed)
	local _, key = pseudorandom_element(pool, pseed)
	return pool[key]
end

function Brainstorm.auto_reroll()
	local s = Brainstorm.SETTINGS.autoreroll
	local seed_found = nil

	if Brainstorm.native then
		-- ----------------------------------------------------------------
		-- Fast path: delegate all filter work to the native C library.
		-- Generate one random starting seed the same way the Lua path does
		-- (using the mouse position / time entropy), then ask C to search
		-- `seedsPerFrame` candidates starting from that seed.
		-- ----------------------------------------------------------------
		local start_seed = random_string(
			8,
			G.CONTROLLER.cursor_hover.T.x * 0.33411983
				+ G.CONTROLLER.cursor_hover.T.y * 0.874146
				+ 0.412311010 * G.CONTROLLER.cursor_hover.time
		)

		local tag_arg           = s.searchTag          or ""
		local voucher_arg       = s.searchVoucher      or ""
		local legendary_arg     = s.searchLegendary    or ""
		local spectral_card_arg = s.searchSpectralCard or ""
		local souls_arg         = s.searchForSoul      or 0
		local inst_obs          = s.instObservatory and true or false

		-- Build comma-separated pack list for C
		local pack_arg = ""
		if s.searchPack and #s.searchPack > 0 then
			pack_arg = table.concat(s.searchPack, ",")
		end

		local result = Brainstorm.native.brainstorm_search(
			start_seed,
			s.seedsPerFrame or 500,
			tag_arg,
			pack_arg,
			souls_arg,
			voucher_arg,
			legendary_arg,
			inst_obs,
			spectral_card_arg
		)
		-- FFI returns a cdata const char*; convert to Lua string
		result = result ~= nil and Brainstorm.ffi.string(result) or ""
		if result ~= "" then
			seed_found = result
		end
	else
		-- ----------------------------------------------------------------
		-- Pure-Lua fallback (slower, used when dylib is unavailable)
		-- ----------------------------------------------------------------
		local rerollsThisFrame = 0
		local extra_num = -0.561892350821
		while not seed_found and rerollsThisFrame < (s.seedsPerFrame or 500) do
			rerollsThisFrame = rerollsThisFrame + 1
			extra_num = extra_num + 0.561892350821
			seed_found = random_string(
				8,
				extra_num
					+ G.CONTROLLER.cursor_hover.T.x * 0.33411983
					+ G.CONTROLLER.cursor_hover.T.y * 0.874146
					+ 0.412311010 * G.CONTROLLER.cursor_hover.time
			)
			Brainstorm.random_state = {
				hashed_seed = pseudohash(seed_found),
			}
			-- Tag search
			if s.searchTag ~= "" then
				local _tag = pseudorandom_element(G.P_CENTER_POOLS["Tag"], Brainstorm.pseudoseed("Tag1" .. seed_found)).key
				if _tag ~= s.searchTag then
					seed_found = nil
				end
			end
			-- Soul search
			if seed_found and s.searchForSoul then
				for i = 1, s.searchForSoul do
					local soul_found = false
					for j = 1, 5 do
						if pseudorandom(Brainstorm.pseudoseed("soul_Tarot1" .. seed_found)) > 0.997 then
							soul_found = true
						end
					end
					if not soul_found then
						seed_found = nil
						break
					end
				end
			end
			-- Pack search
			if seed_found and s.searchPack and #s.searchPack > 0 then
				local cume, it, center = 0, 0, nil
				for k, v in ipairs(G.P_CENTER_POOLS['Booster']) do
					if (not _type or _type == v.kind) then cume = cume + (v.weight or 1) end
				end
				local poll = pseudorandom(Brainstorm.pseudoseed("shop_pack1" .. seed_found)) * cume
				for k, v in ipairs(G.P_CENTER_POOLS['Booster']) do
					if not _type or _type == v.kind then it = it + (v.weight or 1) end
					if it >= poll and it - (v.weight or 1) <= poll then center = v; break end
				end
				local pack_found = false
				for i = 1, #s.searchPack do
					if s.searchPack[i] == center.key then pack_found = true; break end
				end
				if not pack_found then seed_found = nil end
			end
			-- Voucher search (ante 1)
			if seed_found and s.searchVoucher ~= "" then
				local voucher = Brainstorm.predict_voucher(seed_found, 1)
				if voucher ~= s.searchVoucher then seed_found = nil end
			end
			-- Legendary joker search
			if seed_found and s.searchLegendary ~= "" then
				local legendary = Brainstorm.predict_legendary(seed_found)
				if legendary ~= s.searchLegendary then seed_found = nil end
			end
			-- Instant Observatory: ante-1 voucher is Telescope, ante-2 voucher is Observatory
			if seed_found and s.instObservatory then
				local ante1_voucher = Brainstorm.predict_voucher(seed_found, 1)
				if ante1_voucher ~= 'v_telescope' then
					seed_found = nil
				else
					local ante2_voucher = Brainstorm.predict_voucher(seed_found, 2, {v_telescope = true})
					if ante2_voucher ~= 'v_observatory' then seed_found = nil end
				end
			end
		end
	end

	if seed_found then
		local _stake = G.GAME.stake
		G:delete_run()
		G:start_run({
			stake = _stake,
			seed = seed_found,
			challenge = G.GAME and G.GAME.challenge and G.GAME.challenge_tab,
		})
		G.GAME.seeded = false
	end
	return seed_found
end

function Brainstorm.searchParametersMet()
	--note: this appears to be deprecated, so I didn't update it
	if not G or not G.GAME or not G.GAME.round_resets or not G.GAME.round_resets.blind_tags then
		print("One or more variables are nil or undefined")
		return false
	end

	local _tag = G.GAME.round_resets.blind_tags.Small
	if not _tag then
		print("Value of _tag is nil or undefined")
		return false
	end

	if _tag == Brainstorm.SETTINGS.autoreroll.searchTag then
		if Brainstorm.SETTINGS.autoreroll.searchForSoul then
			return true
		end
		-- Check if arcana pack from skip has The Soul
		Brainstorm.random_state = copy_table(G.GAME.pseudorandom)
		for i = 1, 5 do
			if pseudorandom(Brainstorm.pseudoseed("soul_Tarot1")) > 0.997 then
				return true
			end
		end
		return false
	else
		return false
	end
end

function wait(seconds)
	local start = os.clock()
	while os.clock() - start < seconds do
		-- Busy wait
	end
end

function Brainstorm.pseudoseed(key, predict_seed)
	if key == "seed" then
		return math.random()
	end

	if predict_seed then
		local _pseed = pseudohash(key .. (predict_seed or ""))
		_pseed = math.abs(tonumber(string.format("%.13f", (2.134453429141 + _pseed * 1.72431234) % 1)))
		return (_pseed + (pseudohash(predict_seed) or 0)) / 2
	end

	if not Brainstorm.random_state[key] then
		Brainstorm.random_state[key] = pseudohash(key .. (Brainstorm.random_state.seed or ""))
	end

	Brainstorm.random_state[key] =
		math.abs(tonumber(string.format("%.13f", (2.134453429141 + Brainstorm.random_state[key] * 1.72431234) % 1)))
	return (Brainstorm.random_state[key] + (Brainstorm.random_state.hashed_seed or 0)) / 2
end

--Used for reroll UI
--Based on Balatro's attention_text
function Brainstorm.attention_text(args)
    args = args or {}
    args.text = args.text or 'test'
    args.scale = args.scale or 1
    args.colour = copy_table(args.colour or G.C.WHITE)
    args.hold = (args.hold or 0) + 0.1*(G.SPEEDFACTOR)
    args.pos = args.pos or {x = 0, y = 0}
    args.align = args.align or 'cm'
    args.emboss = args.emboss or nil

    args.fade = 1

    if args.cover then
      args.cover_colour = copy_table(args.cover_colour or G.C.RED)
      args.cover_colour_l = copy_table(lighten(args.cover_colour, 0.2))
      args.cover_colour_d = copy_table(darken(args.cover_colour, 0.2))
    else
      args.cover_colour = copy_table(G.C.CLEAR)
    end

    args.uibox_config = {
      align = args.align or 'cm',
      offset = args.offset or {x=0,y=0},
      major = args.cover or args.major or nil,
    }

    G.E_MANAGER:add_event(Event({
      trigger = 'after',
      delay = 0,
      blockable = false,
      blocking = false,
      func = function()
          args.AT = UIBox{
            T = {args.pos.x,args.pos.y,0,0},
            definition =
              {n=G.UIT.ROOT, config = {align = args.cover_align or 'cm', minw = (args.cover and args.cover.T.w or 0.001) + (args.cover_padding or 0), minh = (args.cover and args.cover.T.h or 0.001) + (args.cover_padding or 0), padding = 0.03, r = 0.1, emboss = args.emboss, colour = args.cover_colour}, nodes={
                {n=G.UIT.O, config={draw_layer = 1, object = DynaText({scale = args.scale, string = args.text, maxw = args.maxw, colours = {args.colour},float = true, shadow = true, silent = not args.noisy, args.scale, pop_in = 0, pop_in_rate = 6, rotate = args.rotate or nil})}},
              }},
            config = args.uibox_config
          }
          args.AT.attention_text = true

          args.text = args.AT.UIRoot.children[1].config.object
          args.text:pulse(0.5)

          if args.cover then
            Particles(args.pos.x,args.pos.y, 0,0, {
              timer_type = 'TOTAL',
              timer = 0.01,
              pulse_max = 15,
              max = 0,
              scale = 0.3,
              vel_variation = 0.2,
              padding = 0.1,
              fill=true,
              lifespan = 0.5,
              speed = 2.5,
              attach = args.AT.UIRoot,
              colours = {args.cover_colour, args.cover_colour_l, args.cover_colour_d},
          })
          end
          if args.backdrop_colour then
            args.backdrop_colour = copy_table(args.backdrop_colour)
            Particles(args.pos.x,args.pos.y,0,0,{
              timer_type = 'TOTAL',
              timer = 5,
              scale = 2.4*(args.backdrop_scale or 1),
              lifespan = 5,
              speed = 0,
              attach = args.AT,
              colours = {args.backdrop_colour}
            })
          end
          return true
      end
      }))
      return args
end

function Brainstorm.remove_attention_text(args)
    G.E_MANAGER:add_event(Event({
        trigger = 'after',
        delay = 0,
        blockable = false,
        blocking = false,
        func = function()
          if not args.start_time then
            args.start_time = G.TIMERS.TOTAL
            args.text:pop_out(3)
          else
            --args.AT:align_to_attach()
            args.fade = math.max(0, 1 - 3*(G.TIMERS.TOTAL - args.start_time))
            if args.cover_colour then args.cover_colour[4] = math.min(args.cover_colour[4], 2*args.fade) end
            if args.cover_colour_l then args.cover_colour_l[4] = math.min(args.cover_colour_l[4], args.fade) end
            if args.cover_colour_d then args.cover_colour_d[4] = math.min(args.cover_colour_d[4], args.fade) end
            if args.backdrop_colour then args.backdrop_colour[4] = math.min(args.backdrop_colour[4], args.fade) end
            args.colour[4] = math.min(args.colour[4], args.fade)
            if args.fade <= 0 then
              args.AT:remove()
              return true
            end
          end
        end
      }))
end
