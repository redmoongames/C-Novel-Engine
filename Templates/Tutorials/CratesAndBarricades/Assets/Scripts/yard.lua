local messages = {
    blocked = "На пути стена или другой предмет.",
    occupied = "Место занято игроком или патрулём.",
    outside_map = "Предмет упирается в край карты.",
    spawn_point = "Оставьте свободной точку появления.",
    id_in_use = "Баррикада уже установлена."
}

local function notice(text)
    return {scene = {notice = text}}
end

local function push_crate(world)
    local x, y = world.position("crate")
    local player_x, player_y = world.player_position()
    local dx, dy = x + 8 - player_x, y + 8 - player_y
    if math.abs(dx) + math.abs(dy) > 30 then return notice("Подойдите к ящику.") end
    if math.abs(dx) >= math.abs(dy) then
        x = x + (dx >= 0 and 16 or -16)
    else
        y = y + (dy >= 0 and 16 or -16)
    end
    local moved, reason = world.move("crate", x, y)
    return notice(moved and "Ящик сдвинут на клетку." or messages[reason] or "Ящик не удалось сдвинуть.")
end

local function build(world)
    local placed, reason = world.spawn("Assets/Prefabs/barricade.prefab", "barricade", 224, 96)
    return notice(placed and "Баррикада на месте. Посмотрите, как патруль её обходит."
        or messages[reason] or "Баррикаду не удалось поставить.")
end

return {
    on_event = function(self, context, event)
        if event == "push" then return push_crate(context.world) end
        if event == "build" then return build(context.world) end
    end
}
