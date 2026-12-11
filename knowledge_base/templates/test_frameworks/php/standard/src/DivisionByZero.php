<?php

declare(strict_types=1);

namespace {{Project}};

final class DivisionByZero extends \DomainException
{
    public function __construct()
    {
        parent::__construct('division by zero');
    }
}
