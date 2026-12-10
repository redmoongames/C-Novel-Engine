local duel = {}

local function intent(heavy)
    if heavy then return "The guard prepares a heavy thrust." end
    return "The guard prepares a quick strike."
end

function duel:on_start(context)
    self.heavy = true
    self.charged = false
    return {scene = {
        hero_hp = context.scene.hero_max_hp,
        guard_hp = context.scene.guard_max_hp,
        intent = intent(self.heavy),
        report = "Guarding softens the thrust and strengthens your next strike.",
        damage_dealt = 0,
        damage_taken = 0,
        finished = false
    }}
end

function duel:on_event(context, event)
    local state = context.scene
    if state.finished then
        if event == "continue" then return {load_scene = "aftermath"} end
        return
    end
    if event ~= "strike" and event ~= "guard" then return end

    local guarding = event == "guard"
    local power = self.charged and 4 or 2
    local enemy = math.max(0, state.guard_hp - (guarding and 0 or power))
    local reply = self.heavy and 4 or 1
    if guarding then reply = math.max(0, reply - 3) end
    local hero = math.max(0, state.hero_hp - (enemy == 0 and 0 or reply))
    if enemy == 0 or hero == 0 then
        local won = enemy == 0
        return {
            game = {battle_won = won},
            scene = {
                hero_hp = hero, guard_hp = enemy, finished = true,
                damage_dealt = 0, damage_taken = 0,
                report = won and "You won the duel." or "The guard won the duel."
            }
        }
    end

    self.charged = guarding
    self.heavy = not self.heavy
    return {scene = {
        hero_hp = hero, guard_hp = enemy, intent = intent(self.heavy),
        report = guarding and "You guarded. Your next strike is stronger." or "",
        damage_dealt = state.guard_hp - enemy, damage_taken = state.hero_hp - hero
    }}
end

return duel
