-- SPDX-License-Identifier: Unlicense
local work = {}

local contact_event = "rpg-work-contact"
local end_event = "rpg-work-end"

local function squared_distance(x, y, tx, ty)
    return (x - tx)^2 + (y - ty)^2
end

local function stage_for(target, context)
    local name = target.stage_variable and context.scene[target.stage_variable] or "default"
    return target.stages[name], name
end

local function coordinates(entity, point)
    local angle = math.rad(entity.rotation or 0)
    local cos, sin = math.cos(angle), math.sin(angle)
    local dx, dy = point.face_x or -point.x, point.face_y or -point.y
    return entity.x + point.x * cos - point.y * sin,
           entity.y + point.x * sin + point.y * cos,
           dx * cos - dy * sin, dx * sin + dy * cos
end

local function points_for(target, stage)
    return stage.points or target.points
end

local function at_point(context, command, stage)
    local entity = context.entities.find(command.target.object)
    local point = points_for(command.target, stage)[command.point]
    if not entity or not entity.x or not point then return false end
    local x, y = context.world.player_position()
    local tx, ty, dx, dy = coordinates(entity, point)
    if not x or squared_distance(x, y, tx, ty) > 1 then return false end
    return true, dx, dy
end

local function problem(context, stage)
    if stage.tool and not context.inventory.has(stage.tool.container, stage.tool.item, 1) then
        return stage.tool.message or "Required tool missing."
    end
    if stage.energy then
        local variables = stage.energy.scope == "scene" and context.scene or context.game
        if variables[stage.energy.variable] < stage.energy.minimum then
            return stage.energy.message or "Not enough energy."
        end
    end
end

local function notice(context, text)
    local variable = context.settings.notice_variable
    if variable then return {scene = {[variable] = text}} end
    context.events.emit("rpg-work-notice", {message = text})
    return {}
end

local function stop(self, context)
    local command = self.command
    self.command = nil
    if command.approaching then context.player.cancel() end
    if command.swing and command.swing.idle then
        context.animation.play(command.target.animation, command.swing.idle)
    end
end

local function nearest_target(context)
    local px, py = context.world.player_position()
    if not px then return end
    local best, best_entity, best_stage, best_distance
    for _, target in ipairs(context.settings.targets) do
        local stage = stage_for(target, context)
        local entity = context.entities.find(target.object)
        if stage and not stage.waiting and entity and entity.x then
            local distance = squared_distance(px, py, entity.x, entity.y)
            if distance <= target.reach^2 and (not best_distance or distance < best_distance) then
                best, best_entity, best_stage, best_distance = target, entity, stage, distance
            end
        end
    end
    return best, best_entity, best_stage
end

function work:on_start(context)
    assert(context.settings and type(context.settings.targets) == "table", "Interaction work requires settings.targets")
    for _, target in ipairs(context.settings.targets) do
        assert(type(target.object) == "string" and type(target.animation) == "string" and
               type(target.reach) == "number" and target.reach > 0 and type(target.points) == "table" and
               type(target.stages) == "table", "Invalid work target settings")
    end
    context.events.on(contact_event)
    context.events.on(end_event)
end

function work:on_input(context, action)
    if action ~= "interact" then return end
    local input = context.input.action(action)
    if input.cancelled and self.command then stop(self, context) end
    if self.command then return {handled = true} end
    local target, entity, stage = nearest_target(context)
    if not target then return end
    if not input.held then return {handled = true} end

    local best_point, best_length, bx, by
    for index, point in ipairs(points_for(target, stage)) do
        local x, y = coordinates(entity, point)
        local length = context.player.route(x, y)
        if length and (not best_length or length < best_length) then
            best_point, best_length, bx, by = index, length, x, y
        end
    end
    if not best_point or not context.player.move_to(bx, by) then
        local reply = notice(context, target.blocked_message or "No work point is reachable.")
        reply.handled = true
        return reply
    end
    self.command = {target = target, point = best_point, approaching = true}
    return {handled = true}
end

function work:fixed_update(context)
    local command = self.command
    if not command then return end
    local input = context.input.action("interact")
    local stage, name = stage_for(command.target, context)
    if command.swing and command.swing.applied and command.swing.stage ~= name then
        command.swing = nil
    end
    if (input.cancelled and not input.pressed) or (not input.held and not command.swing) then
        stop(self, context)
        return
    end
    if command.approaching then
        local result = context.player.movement()
        if result == "moving" then return end
        if result ~= "arrived" then
            stop(self, context)
            if result == "blocked" then
                return notice(context, command.target.blocked_message or "The route to the work point is blocked.")
            end
            return
        end
        command.approaching = false
    end
    if command.swing then return end

    if not stage then stop(self, context); return end
    if stage.waiting then return end
    local at, dx, dy = at_point(context, command, stage)
    if not at then
        stop(self, context)
        return notice(context, command.target.blocked_message or "The work point is unavailable.")
    end
    local warning = problem(context, stage)
    if warning then stop(self, context); return notice(context, warning) end
    if command.facing_stage ~= name then
        if not context.player.face(dx, dy) then
            stop(self, context)
            return notice(context, "Invalid direction at the work point.")
        end
        command.facing_stage = name
        return
    end
    local point = points_for(command.target, stage)[command.point]
    local clip = point.clip or stage.clip
    if not clip or not context.animation.play(command.target.animation, clip) then
        stop(self, context)
        return notice(context, "The work animation is unavailable.")
    end
    command.swing = {stage = name, clip = clip, idle = stage.idle_clip}
end

function work:on_event(context, event, payload)
    local command = self.command
    local swing = command and command.swing
    if not swing or not payload or payload.object ~= command.target.animation or payload.clip ~= swing.clip then return end
    if context.input.action("interact").cancelled then stop(self, context); return end
    if event == end_event then
        if swing.idle then context.animation.play(command.target.animation, swing.idle) end
        command.swing = nil
        return
    end
    if event ~= contact_event or swing.applied then return end
    local stage, name = stage_for(command.target, context)
    if not stage or name ~= swing.stage or not at_point(context, command, stage) then stop(self, context); return end
    local warning = problem(context, stage)
    if warning then stop(self, context); return notice(context, warning) end
    swing.applied = true
    context.events.emit(stage.effect, {target = command.target.object, stage = name, point = command.point})
end

return work
