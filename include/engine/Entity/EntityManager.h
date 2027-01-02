#ifndef ENTITYMANAGER_H
#define ENTITYMANAGER_H

#include <list>

#include "Entity/Entity.h"

class EntityManager
{
    public:
        void AddEntity(Entity entity);
        bool RemoveEntity(int i);

        //updates all tracked entities
        void Update();
    private:
        std::list<Entity> entities;
        
};

#endif